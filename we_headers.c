/* we_headers.c -- which headers a C or C++ source is compiled with.
 *
 * See we_headers.h.
 */
#include "we_headers.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_path.h"
#include "we_progname.h"
#include "we_read.h"
#include "we_seen.h"
#include "we_startcmd.h"

#define HEADERS_LINE_ROOM  WPE_PATH_SIZE   /* what is kept of a line; an include fits in it */
#define HEADERS_FIRST_ROOM 16              /* what a list starts with, doubled when full */
#define HEADERS_RAW_NAME   16              /* the longest name a raw string's end may have */
#define HEADERS_NONE_AHEAD (EOF - 1)       /* no character was taken too many */

#define HEADERS_DIRECTIVE_LETTERS "abcdefghijklmnopqrstuvwxyz_"
#define HEADERS_NAME_LETTERS HEADERS_DIRECTIVE_LETTERS "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
#define HEADERS_BOM "\xEF\xBB\xBF"          /* what some editors write before the first line */

/* Where a header is searched, in the compiler's order: the option that names
   a folder, or the environment variable that holds a list of them. */
static const struct {
 const char *name;
 int environment;
 int quoted;       /* for "name" only */
} headers_places[] = {
 { "-iquote", 0, 1 }, { "-I", 0, 0 }, { "CPATH", 1, 0 }, { "-isystem", 0, 0 },
 { "C_INCLUDE_PATH", 1, 0 }, { "CPLUS_INCLUDE_PATH", 1, 0 }, { "-idirafter", 0, 0 }
};
/* The options that name a file read before the source. */
static const char *const headers_file_options[] = { "-include", "-imacros" };
/* The directives that read a file. */
#define HEADERS_NEXT "include_next"
static const char *const headers_reading[] = { "include", HEADERS_NEXT, "import", "embed" };
#define HEADERS_COUNT(list) (sizeof (list) / sizeof (list)[0])

/* A header to look at.  One of an installed package only gives its state. */
typedef struct {
 char *name;
 int package;
} HeadersName;

/* Two texts: a macro and what it stands for, or a macro an include line names
   and the file that line is in. */
typedef struct {
 char *name, *text;
} HeadersPair;

typedef struct {
 HeadersPair *pairs;
 int n, room;
} HeadersPairs;

/* One look: the names still to read, in the order they were met, and the
   files already read.  A list and not a call per include: headers include
   each other, and a long chain of them would use up the open files and the
   stack. */
typedef struct {
 const WpeHeadersAsk *ask;
 HeadersName *names;
 int n, room;
 WpeSeen *read;
 int read_n, read_room;
 HeadersPairs defines, wanted;
 int defines_done, wanted_done;    /* how many of them the last pairing knew */
} HeadersLook;

/* Where one file's reading stands. */
typedef struct {
 FILE *fp;
 int ahead;                    /* the character read too many, or HEADERS_NONE_AHEAD */
 char line[HEADERS_LINE_ROOM]; /* the line in hand, without its comments             */
 size_t n;
 int if_depth;                 /* how many conditionals are open                     */
 int skip_depth;               /* the one of "#if 0" that hides lines, or 0          */
} HeadersFile;

/* Where a search through the folders stands. */
typedef struct {
 size_t place;
 int at;             /* the next word of the command line; 1 once the list is open */
 const char *list;   /* what is left of a list in the environment                  */
} HeadersAt;

/* -------------------------------------------------------------- lines ---- */

/** headers_char - The next character; a line that ends in a "\" goes on in the next. */
static int headers_char(HeadersFile *file)
{
 int c = file->ahead;

 file->ahead = HEADERS_NONE_AHEAD;
 while (c == HEADERS_NONE_AHEAD)
 {
  if ((c = getc_unlocked(file->fp)) != '\\')
   break;
  if ((c = getc_unlocked(file->fp)) == '\r')
   c = getc_unlocked(file->fp);
  if (c == '\n')
  {
   c = HEADERS_NONE_AHEAD;
   continue;
  }
  if (c != EOF)
   ungetc(c, file->fp);
  return '\\';
 }
 return c;
}

/** headers_put - Keep @c in the line; what is longer than an include is dropped. */
static void headers_put(HeadersFile *file, int c)
{
 if (file->n < sizeof file->line - 1)
  file->line[file->n++] = (char)(c ? c : ' ');
}

/**
 * headers_comment - Read a comment to its end.
 * @file: behind a "/".
 * Return: 1 when one began there, else 0 with nothing read.
 */
static int headers_comment(HeadersFile *file)
{
 int c = headers_char(file), before = 0;

 if (c == '/')
 {
  while ((c = headers_char(file)) != EOF && c != '\n')
   ;
  file->ahead = c;
  return 1;
 }
 if (c != '*')
 {
  file->ahead = c;
  return 0;
 }
 while ((c = headers_char(file)) != EOF && !(before == '*' && c == '/'))
  before = c;
 return 1;
}

/** headers_literal - Keep a text up to its @end; the line's end ends it too. */
static void headers_literal(HeadersFile *file, int end)
{
 int c;

 while ((c = headers_char(file)) != EOF && c != '\n')
 {
  headers_put(file, c);
  if (c == end)
   return;
  if (c == '\\' && (c = headers_char(file)) != EOF)
   headers_put(file, c);
 }
 file->ahead = c;
}

/** headers_raw_begins - Is the quote behind the line in hand one of R"(...)"? */
static int headers_raw_begins(const HeadersFile *file)
{
 size_t n = file->n, start;

 if (n == 0 || n == sizeof file->line - 1 || file->line[n - 1] != 'R')
  return 0;
 for (start = n - 1; start > 0 && strchr(HEADERS_NAME_LETTERS, file->line[start - 1]); start--)
  ;
 n -= start;
 return n == 1 || (n == 2 && strchr("uUL", file->line[start])) ||
        (n == 3 && !strncmp(file->line + start, "u8", 2));
}

/**
 * headers_raw - Read a raw string to its end, over all its lines.
 * @file: behind its quote.
 *
 * What the user gets: a help text that holds a slash and a star in such a
 * string hides no include line below it.
 */
static void headers_raw(HeadersFile *file)
{
 char name[HEADERS_RAW_NAME + 1];
 int c, n = 0, met = -1;          /* how much of )name" was met, or -1 */

 while ((c = headers_char(file)) != EOF && c != '(')
 {
  if (c == '"' || c == '\n' || n == HEADERS_RAW_NAME)
  {
   file->ahead = c == '"' ? HEADERS_NONE_AHEAD : c;
   return;                        /* no raw string after all */
  }
  name[n++] = (char)c;
 }
 while ((c = headers_char(file)) != EOF)
 {
  if (met == n && c == '"')
   return;
  if (met >= 0 && met < n && c == (unsigned char)name[met])
   met++;
  else
   met = c == ')' ? 0 : -1;
 }
}

/** headers_directive - What stands behind the line's #, or NULL. */
static char *headers_directive(HeadersFile *file)
{
 char *p = file->line;

 file->line[file->n] = '\0';
 while (isspace((unsigned char)*p))
  p++;
 if (*p != '#')
  return NULL;
 for (p++; isspace((unsigned char)*p); p++)
  ;
 return p;
}

/** headers_is - Is the directive @p the one called @name? */
static int headers_is(const char *p, const char *name)
{
 size_t len = strspn(p, HEADERS_DIRECTIVE_LETTERS);

 return len == strlen(name) && !strncmp(p, name, len);
}

/** headers_behind - What stands behind the directive's word and its blanks. */
static const char *headers_behind(const char *p)
{
 for (p += strspn(p, HEADERS_DIRECTIVE_LETTERS); isspace((unsigned char)*p); p++)
  ;
 return p;
}

/** headers_target - What a directive that reads a file names, or NULL for another. */
static const char *headers_target(const char *p)
{
 size_t k;

 for (k = 0; k < HEADERS_COUNT(headers_reading); k++)
  if (headers_is(p, headers_reading[k]))
   return headers_behind(p);
 return NULL;
}

/** headers_name_opens - Does a "<" behind the line in hand open a header's name? */
static int headers_name_opens(HeadersFile *file)
{
 const char *p = headers_directive(file), *target = p ? headers_target(p) : NULL;

 return target && !*target;
}

/**
 * headers_line - Read the next line, its comments and its joins taken out.
 * Return: 0 at the end of the file.
 */
static int headers_line(HeadersFile *file)
{
 int c;

 file->n = 0;
 while ((c = headers_char(file)) != EOF && c != '\n')
 {
  if (c == '/' && headers_comment(file))
   c = ' ';
  if (c == '"' && headers_raw_begins(file))
  {
   headers_raw(file);
   continue;
  }
  if (c == '<' && headers_name_opens(file))
  {
   headers_put(file, c);
   headers_literal(file, '>');
   continue;
  }
  headers_put(file, c);
  if (c == '"' || c == '\'')
   headers_literal(file, c);
 }
 return c != EOF || file->n > 0;
}

/** headers_never - Is the directive @p "#if 0", with nothing more to it? */
static int headers_never(const char *p)
{
 if (!headers_is(p, "if"))
  return 0;
 p = headers_behind(p);
 if (*p++ != '0')
  return 0;
 while (isspace((unsigned char)*p))
  p++;
 return *p == '\0';
}

/**
 * headers_conditional - Follow the conditionals, to know what "#if 0" hides.
 *
 * Any other condition counts as true, and so does each part behind it: one
 * header too many costs a look, one too few an old program.
 */
static void headers_conditional(const char *p, HeadersFile *file)
{
 if (headers_is(p, "ifdef") || headers_is(p, "ifndef") || headers_is(p, "if"))
 {
  file->if_depth++;
  if (!file->skip_depth && headers_never(p))
   file->skip_depth = file->if_depth;
  return;
 }
 if (strncmp(p, "el", 2) && !headers_is(p, "endif"))
  return;                         /* the "el" ones: else, elif, elifdef, elifndef */
 if (file->skip_depth == file->if_depth)
  file->skip_depth = 0;
 if (headers_is(p, "endif") && file->if_depth > 0)
  file->if_depth--;
}

/**
 * headers_quoted_name - The name in "name" or <name>.
 * @quoted: receives 1 for the first and 0 for the second.
 * Return: a new text, or NULL when @p begins with neither.
 */
static char *headers_quoted_name(const char *p, int *quoted)
{
 const char *end;

 if (*p != '"' && *p != '<')
  return NULL;
 *quoted = *p == '"';
 p++;
 if ((end = strchr(p, *quoted ? '"' : '>')) == NULL || end == p)
  return NULL;
 return wpe_fmt_dup_bytes(p, (size_t)(end - p));
}

/* ------------------------------------------------- where a name leads ---- */

/** headers_there - Is there a file to include under @path? */
static int headers_there(const char *path)
{
 struct stat st;

 return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

/**
 * headers_option - The next value of an option in the compile's words.
 * @ask: the words; @at: where to go on, 0 at first, moved on; @option: its
 * name, the value behind it or in the next word.
 * Return: the value, or NULL when there is no more.
 */
static const char *headers_option(const WpeHeadersAsk *ask, int *at, const char *option)
{
 size_t len = strlen(option);

 while (*at < ask->nwords)
 {
  const char *word = ask->words[(*at)++];

  if (!word || strncmp(word, option, len))
   continue;
  if (word[len])
   return word + len;
  if (*at < ask->nwords)
   return ask->words[(*at)++];
 }
 return NULL;
}

/**
 * headers_of_list - The next folder of a list in the environment.
 * @variable: its name; @at: where the search stands, moved on.
 * Return: a new text, "." for an empty one as the compiler reads it, or NULL
 * when there is no more.
 */
static char *headers_of_list(const char *variable, HeadersAt *at)
{
 const char *folder;
 size_t len;

 if (!at->at)
 {
  at->list = getenv(variable);
  at->at = 1;
  if (at->list && !at->list[0])
   at->list = NULL;
 }
 if ((folder = at->list) == NULL)
  return NULL;
 len = strcspn(folder, ":");
 at->list = folder[len] ? folder + len + 1 : NULL;
 return len ? wpe_fmt_dup_bytes(folder, len) : wpe_fmt_dup(".");
}

/**
 * headers_next_folder - The next folder the compiler searches.
 * @at: where the search stands, all 0 at first, moved on; @quoted: 1 for "name".
 * Return: a new text, or NULL when there is no more.
 */
static char *headers_next_folder(const WpeHeadersAsk *ask, HeadersAt *at, int quoted)
{
 const char *value;
 char *folder;

 for (; at->place < HEADERS_COUNT(headers_places); at->place++, at->at = 0)
 {
  if (headers_places[at->place].quoted && !quoted)
   continue;
  if (headers_places[at->place].environment)
  {
   if ((folder = headers_of_list(headers_places[at->place].name, at)) != NULL)
    return folder;
  }
  else if ((value = headers_option(ask, &at->at, headers_places[at->place].name)) != NULL)
   return wpe_fmt_dup("%s", value);
 }
 return NULL;
}

/**
 * headers_of_package - Does @folder hold the headers of an installed package?
 *
 * They would be read by the thousand at every F9.  A folder of a colleague is
 * none, though the user cannot write in it: his edits are compiled too.
 */
static int headers_of_package(const char *folder)
{
 struct stat st;

 return folder[0] == '/' && access(folder, W_OK) != 0 &&
        stat(folder, &st) == 0 && st.st_uid == 0;
}

/**
 * headers_in_folders - Look for @name in the folders the compile searches.
 * @at: where the search stands, moved behind the folder that has it.
 * @found: receives the file, its name NULL when no more folder has one.
 */
static void headers_in_folders(const WpeHeadersAsk *ask, const char *name, int quoted,
                               HeadersAt *at, HeadersName *found)
{
 char *folder;

 found->package = 0;
 while ((folder = headers_next_folder(ask, at, quoted)) != NULL)
 {
  found->name = wpe_fmt_dup("%s/%s", folder, name);
  if (found->name && headers_there(found->name))
  {
   found->package = headers_of_package(folder);
   free(folder);
   return;
  }
  free(found->name);
  free(folder);
 }
 found->name = NULL;
}

/** headers_beside - @name next to @file, which includes it: a new path, or NULL. */
static char *headers_beside(const char *file, const char *name)
{
 const char *slash = strrchr(file, '/');
 char *path;

 if (!slash)
  return headers_there(name) ? wpe_fmt_dup("%s", name) : NULL;
 path = wpe_fmt_dup("%.*s%s", (int)(slash - file + 1), file, name);
 if (path && headers_there(path))
  return path;
 free(path);
 return NULL;
}

/* ----------------------------------------------------------- the look ---- */

/**
 * headers_grown - Room for one more in a list.
 * @list: its entries, @n of them in *@room places of @size bytes.
 * Return: the list, which may have moved, or NULL with the old one as it was.
 */
static void *headers_grown(void *list, int n, int *room, size_t size)
{
 int more = *room ? 2 * *room : HEADERS_FIRST_ROOM;
 void *grown;

 if (n < *room)
  return list;
 if ((grown = realloc(list, size * (size_t)more)) != NULL)
  *room = more;
 return grown;
}

/** headers_queue - Look at @name later; it is the look's from here on, NULL is left out. */
static void headers_queue(HeadersLook *look, char *name, int package)
{
 HeadersName *names;

 if (!name)
  return;
 if ((names = headers_grown(look->names, look->n, &look->room, sizeof *names)) == NULL)
 {
  free(name);
  return;
 }
 look->names = names;
 look->names[look->n].name = name;
 look->names[look->n++].package = package;
}

/**
 * headers_queue_found - Queue the file an include line means.
 * @from: the file the line is in; @name: the name; @quoted: 1 for "name".
 *
 * As the compiler looks: "name" beside the file first, then the folders.
 * "name" found nowhere stays as written; <name> is the system's then.
 */
static void headers_queue_found(HeadersLook *look, const char *from, const char *name, int quoted)
{
 HeadersAt at = { 0, 0, NULL };
 HeadersName found = { NULL, 0 };

 if (name[0] != '/')
 {
  if (quoted)
   found.name = headers_beside(from, name);
  if (!found.name)
   headers_in_folders(look->ask, name, quoted, &at, &found);
 }
 if (!found.name && (quoted || name[0] == '/'))
  found.name = wpe_fmt_dup("%s", name);
 headers_queue(look, found.name, found.package);
}

/**
 * headers_queue_every - Queue each file an include_next line may mean.
 *
 * Which one it is hangs on the folder the header with the line was found in:
 * all of them are looked at.
 */
static void headers_queue_every(HeadersLook *look, const char *from, const char *name)
{
 HeadersAt at = { 0, 0, NULL };
 HeadersName found;

 headers_queue(look, headers_beside(from, name), 0);
 for (;;)
 {
  headers_in_folders(look->ask, name, 1, &at, &found);
  if (!found.name)
   return;
  headers_queue(look, found.name, found.package);
 }
}

/**
 * headers_pair - Note a pair, once.
 * @name/@len: its name; @text: its text.
 * @once: 1 to look first whether the pair is there.
 */
static void headers_pair(HeadersPairs *list, const char *name, size_t len, const char *text, int once)
{
 HeadersPair *pairs, pair;
 int i;

 for (i = 0; once && i < list->n; i++)
  if (!strncmp(list->pairs[i].name, name, len) && !list->pairs[i].name[len] &&
      !strcmp(list->pairs[i].text, text))
   return;
 if ((pairs = headers_grown(list->pairs, list->n, &list->room, sizeof *pairs)) == NULL)
  return;
 list->pairs = pairs;
 pair.name = wpe_fmt_dup_bytes(name, len);
 pair.text = wpe_fmt_dup("%s", text);
 if (pair.name && pair.text)
 {
  list->pairs[list->n++] = pair;
  return;
 }
 free(pair.name);
 free(pair.text);
}

/** headers_pairs_end - Free a list of pairs. */
static void headers_pairs_end(HeadersPairs *list)
{
 int i;

 for (i = 0; i < list->n; i++)
 {
  free(list->pairs[i].name);
  free(list->pairs[i].text);
 }
 free(list->pairs);
}

/** headers_want - Note that @from includes what the macro at @name stands for. */
static void headers_want(HeadersLook *look, const char *name, const char *from)
{
 size_t len = strspn(name, HEADERS_NAME_LETTERS);

 if (len)
  headers_pair(&look->wanted, name, len, from, 1);
}

/** headers_define - Note a macro that may stand for a header: @name, then its text behind @gap. */
static void headers_define(HeadersLook *look, const char *name, const char *gap)
{
 size_t len = strspn(name, HEADERS_NAME_LETTERS);
 const char *text = name + len;

 if (!len || !*text || !strchr(gap, *text))
  return;
 while (*text && strchr(gap, *text))
  text++;
 if (*text == '"' || *text == '<' || strspn(text, HEADERS_NAME_LETTERS))
  headers_pair(&look->defines, name, len, text, 0);
}

/** headers_queue_macros - Queue the headers of the include lines that name a macro. */
static void headers_queue_macros(HeadersLook *look)
{
 int w, d, quoted;
 char *name;

 for (w = 0; w < look->wanted.n; w++)       /* a macro of a macro adds to them */
  for (d = 0; d < look->defines.n; d++)
  {
   const char *from = look->wanted.pairs[w].text, *text = look->defines.pairs[d].text;

   if (strcmp(look->wanted.pairs[w].name, look->defines.pairs[d].name))
    continue;
   if ((name = headers_quoted_name(text, &quoted)) != NULL)
    headers_queue_found(look, from, name, quoted);
   else
    headers_want(look, text, from);
   free(name);
  }
 look->wanted_done = look->wanted.n;
 look->defines_done = look->defines.n;
}

/** headers_more - Is there a name @i to look at? */
static int headers_more(HeadersLook *look, int i)
{
 if (i == look->n && look->wanted.n &&
     (look->wanted_done != look->wanted.n || look->defines_done != look->defines.n))
  headers_queue_macros(look);
 return i < look->n;
}

/**
 * headers_read_before - Was the file under @name read in this look already?
 *
 * The file and not the name: a link or another spelling is the same file.  A
 * file met for the first time is noted.
 */
static int headers_read_before(HeadersLook *look, const char *name)
{
 WpeSeen file, *grown;
 int i;

 if (wpe_seen_look_name(name, 1, &file))
  return 0;                         /* not there: nothing in it to follow */
 for (i = 0; i < look->read_n; i++)
  if (wpe_seen_judge(&look->read[i], &file) != WPE_SEEN_OTHER)
   return 1;                        /* one touched meanwhile counts too: the look must end */
 if ((grown = headers_grown(look->read, look->read_n, &look->read_room, sizeof *grown)) == NULL)
  return 1;                         /* no room to remember it: stop here */
 look->read = grown;
 look->read[look->read_n++] = file;
 return 0;
}

/** headers_follow - Queue what the directive @p of the file @from reads. */
static void headers_follow(HeadersLook *look, const char *from, const char *p)
{
 const char *target = headers_target(p);
 char *name;
 int quoted;

 if (!target)
 {
  if (headers_is(p, "define"))
   headers_define(look, headers_behind(p), " \t");
  return;
 }
 if ((name = headers_quoted_name(target, &quoted)) == NULL)
  headers_want(look, target, from);
 else if (headers_is(p, HEADERS_NEXT))
  headers_queue_every(look, from, name);
 else
  headers_queue_found(look, from, name, quoted);
 free(name);
}

/**
 * headers_scan_file - Queue the headers @name includes.
 *
 * A header that is missing is the compiler's to report.  One that is there
 * and cannot be read (a pipe, a device, no permission) counts, so the build
 * runs and the compiler says what is wrong with it.
 * Return: 1 when @name is there and cannot be read, else 0.
 */
static int headers_scan_file(HeadersLook *look, const char *name)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN("header");
 WpeReadOutcome o;
 HeadersFile file;
 const char *bom = HEADERS_BOM;
 char *p;

 if ((file.fp = wpe_read_stream_open(name, &ask, &o)) == NULL)
  return !wpe_read_outcome_missing(&o);
 file.if_depth = file.skip_depth = 0;
 file.ahead = HEADERS_NONE_AHEAD;
 while (*bom && (file.ahead = headers_char(&file)) == (unsigned char)*bom)
 {
  file.ahead = HEADERS_NONE_AHEAD;
  bom++;
 }
 while (headers_line(&file))
 {
  if ((p = headers_directive(&file)) == NULL)
   continue;
  headers_conditional(p, &file);
  if (!file.skip_depth)
   headers_follow(look, name, p);
 }
 fclose(file.fp);
 return 0;
}

/** headers_of_the_command - Queue what -include and -imacros name, and note what -D defines. */
static void headers_of_the_command(HeadersLook *look)
{
 const char *value;
 size_t k;
 int at;

 for (k = 0; k < HEADERS_COUNT(headers_file_options); k++)
  for (at = 0; (value = headers_option(look->ask, &at, headers_file_options[k])) != NULL; )
   headers_queue_found(look, "", value, 1);
 for (at = 0; (value = headers_option(look->ask, &at, "-D")) != NULL; )
  headers_define(look, value, "=");
}

/** headers_add_state - Put the header @name, as it now is, into @states. */
static void headers_add_state(const char *name, unsigned long long *states)
{
 char state[WPE_PATH_MSG_MAX];

 wpe_startcmd_source_state(name, state, sizeof state);
 *states = wpe_progname_hash(wpe_progname_hash(*states, name), state);
}

/** headers_look_end - Free what a look took. */
static void headers_look_end(HeadersLook *look)
{
 int i;

 for (i = 0; i < look->n; i++)
  free(look->names[i].name);
 free(look->names);
 free(look->read);
 headers_pairs_end(&look->defines);
 headers_pairs_end(&look->wanted);
}

/** wpe_headers_look - See we_headers.h. */
int wpe_headers_look(const char *source, const WpeHeadersAsk *ask, unsigned long long *states)
{
 HeadersLook look;
 int i, saved, unread = 0;

 memset(&look, 0, sizeof look);
 look.ask = ask;
 headers_queue(&look, wpe_fmt_dup("%s", source), 0);
 headers_of_the_command(&look);
 for (i = 0; headers_more(&look, i); i++)
 {
  const char *name = look.names[i].name;

  if (look.names[i].package)
  {
   headers_add_state(name, states);
   continue;
  }
  /* The source was saved by the build that asks; what it includes is saved
     here, before it is read: a save may put a new file under the name.  A
     file saved here is read again although it was read under another name
     before; saved once, it has no edits left, so the look ends. */
  saved = i ? ask->save(ask->who, name) : 0;
  if (saved < 0)
   break;
  if (headers_read_before(&look, name) && !saved)
   continue;
  if (i)
   headers_add_state(name, states);
  unread += headers_scan_file(&look, name);
 }
 headers_look_end(&look);
 return unread;
}
