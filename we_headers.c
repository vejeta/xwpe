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

#define HEADERS_LINE_ROOM  WPE_PATH_SIZE   /* one read; an include line fits in it */
#define HEADERS_FIRST_ROOM 16              /* what a list starts with, doubled when full */

#define HEADERS_DIRECTIVE_LETTERS "abcdefghijklmnopqrstuvwxyz_"

/* The options that name a folder to search, in the order they are searched,
   and those that name a file read before the source. */
#define HEADERS_FOR_QUOTED "-iquote"
static const char *const headers_folder_options[] = { HEADERS_FOR_QUOTED, "-I", "-isystem", "-idirafter" };
static const char *const headers_file_options[] = { "-include", "-imacros" };
#define HEADERS_COUNT(list) (sizeof (list) / sizeof (list)[0])

/* One look: the names still to read, in the order they were met, and the
   files already read.  A list and not a call per include: headers include
   each other, and a long chain of them would use up the open files and the
   stack. */
typedef struct {
 const WpeHeadersAsk *ask;
 char **names;
 int n, room;
 WpeSeen *read;
 int read_n, read_room;
} HeadersLook;

/* Where one file's reading stands between two lines. */
typedef struct {
 FILE *fp;
 char line[HEADERS_LINE_ROOM];
 int if_depth;     /* how many conditionals are open              */
 int skip_depth;   /* the one of "#if 0" that hides lines, or 0   */
} HeadersFile;

/* -------------------------------------------------------------- lines ---- */

/**
 * headers_after_comment - The text behind a block comment.
 * @p: behind its opening; @file: read on while the comment goes on.
 * Return: NULL when the file ends first.
 */
static char *headers_after_comment(char *p, HeadersFile *file)
{
 char *end;

 while ((end = strstr(p, "*/")) == NULL)
 {
  if (!fgets(file->line, sizeof file->line, file->fp))
   return NULL;
  p = file->line;
 }
 return end + 2;
}

/** headers_text - The first text of the line in hand, or NULL when it has none. */
static char *headers_text(HeadersFile *file)
{
 char *p = file->line;

 for (;;)
 {
  while (isspace((unsigned char)*p))
   p++;
  if (p[0] != '/' || p[1] != '*')
   break;
  if ((p = headers_after_comment(p + 2, file)) == NULL)
   return NULL;
 }
 return *p ? p : NULL;
}

/** headers_directive - What stands behind the line's #, or NULL. */
static char *headers_directive(HeadersFile *file)
{
 char *p = headers_text(file);

 if (!p || *p != '#')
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

/** headers_never - Is the directive @p "#if 0", with nothing more to it? */
static int headers_never(const char *p)
{
 if (!headers_is(p, "if"))
  return 0;
 for (p += strlen("if"); *p == ' ' || *p == '\t'; p++)
  ;
 if (*p++ != '0')
  return 0;
 while (isspace((unsigned char)*p))
  p++;
 return *p == '\0' || *p == '/';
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
 if (!headers_is(p, "else") && !headers_is(p, "elif") && !headers_is(p, "endif"))
  return;
 if (file->skip_depth == file->if_depth)
  file->skip_depth = 0;
 if (headers_is(p, "endif") && file->if_depth > 0)
  file->if_depth--;
}

/**
 * headers_included - The name in an include line.
 * @p: the directive; its name is closed in place; @quoted: receives 1 for
 * "name" and 0 for <name>.
 * Return: the name, or NULL for another directive or a macro.
 */
static char *headers_included(char *p, int *quoted)
{
 char *end;

 if (!headers_is(p, "include"))
  return NULL;
 for (p += strlen("include"); isspace((unsigned char)*p); p++)
  ;
 if (*p != '"' && *p != '<')
  return NULL;
 *quoted = *p == '"';
 p++;
 if ((end = strchr(p, *quoted ? '"' : '>')) == NULL || end == p)
  return NULL;
 *end = '\0';
 return p;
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
 * name; @joined: 1 when the value may stand right behind the name.
 * Return: the value, or NULL when there is no more.
 */
static const char *headers_option(const WpeHeadersAsk *ask, int *at, const char *option, int joined)
{
 size_t len = strlen(option);

 while (*at < ask->nwords)
 {
  const char *word = ask->words[(*at)++];

  if (!word || strncmp(word, option, len))
   continue;
  if (word[len] && joined)
   return word + len;
  if (!word[len] && *at < ask->nwords)
   return ask->words[(*at)++];
 }
 return NULL;
}

/**
 * headers_not_his - Is @folder one whose files the user does not edit?
 *
 * The headers of installed packages, which -I names too, would be read by the
 * thousand at every F9.
 */
static int headers_not_his(const char *folder)
{
 return folder[0] == '/' && access(folder, W_OK) != 0;
}

/**
 * headers_in_folders - Look for @name in the folders the compile searches.
 * @found: receives a new path, or NULL when the file is not the user's.
 * Return: 1 when a folder has it.
 */
static int headers_in_folders(const WpeHeadersAsk *ask, const char *name, int quoted, char **found)
{
 const char *folder;
 char *path;
 size_t k;
 int at;

 *found = NULL;
 for (k = 0; k < HEADERS_COUNT(headers_folder_options); k++)
 {
  if (!quoted && !strcmp(headers_folder_options[k], HEADERS_FOR_QUOTED))
   continue;
  for (at = 0; (folder = headers_option(ask, &at, headers_folder_options[k], 1)) != NULL; )
  {
   if ((path = wpe_fmt_dup("%s/%s", folder, name)) != NULL && headers_there(path))
   {
    if (headers_not_his(folder))
     free(path);
    else
     *found = path;
    return 1;
   }
   free(path);
  }
 }
 return 0;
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

/**
 * headers_find - The file an include line means.
 * @file: the file the line is in; @name: the name; @quoted: 1 for "name".
 *
 * As the compiler looks: "name" beside the file first, then the folders of
 * the command line.  "name" found nowhere stays as written.
 * Return: a new path, or NULL for a header that is not looked at.
 */
static char *headers_find(const WpeHeadersAsk *ask, const char *file, const char *name, int quoted)
{
 char *path;

 if (name[0] == '/')
  return wpe_fmt_dup("%s", name);
 if (quoted && (path = headers_beside(file, name)) != NULL)
  return path;
 if (headers_in_folders(ask, name, quoted, &path))
  return path;
 return quoted ? wpe_fmt_dup("%s", name) : NULL;
}

/* ----------------------------------------------------------- the look ---- */

/** headers_queue - Read @name later; it is the look's from here on, NULL is left out. */
static void headers_queue(HeadersLook *look, char *name)
{
 if (!name)
  return;
 if (look->n == look->room)
 {
  int room = look->room ? 2 * look->room : HEADERS_FIRST_ROOM;
  char **names = realloc(look->names, sizeof *names * (size_t)room);

  if (!names)
  {
   free(name);
   return;
  }
  look->names = names;
  look->room = room;
 }
 look->names[look->n++] = name;
}

/**
 * headers_read_before - Was the file under @name read in this look already?
 *
 * The file and not the name: a link or another spelling is the same file.  A
 * file met for the first time is noted.
 */
static int headers_read_before(HeadersLook *look, const char *name)
{
 WpeSeen file;
 int i;

 if (wpe_seen_look_name(name, 1, &file))
  return 0;                         /* not there: nothing in it to follow */
 for (i = 0; i < look->read_n; i++)
  if (wpe_seen_judge(&look->read[i], &file) != WPE_SEEN_OTHER)
   return 1;                        /* one touched meanwhile counts too: the look must end */
 if (look->read_n == look->read_room)
 {
  int room = look->read_room ? 2 * look->read_room : HEADERS_FIRST_ROOM;
  WpeSeen *grown = realloc(look->read, sizeof *grown * (size_t)room);

  if (!grown)
   return 1;                        /* no room to remember it: stop here */
  look->read = grown;
  look->read_room = room;
 }
 look->read[look->read_n++] = file;
 return 0;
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
 char *p, *header;
 int quoted;

 if ((file.fp = wpe_read_stream_open(name, &ask, &o)) == NULL)
  return !wpe_read_outcome_missing(&o);
 file.if_depth = file.skip_depth = 0;
 while (fgets(file.line, sizeof file.line, file.fp))
 {
  if ((p = headers_directive(&file)) == NULL)
   continue;
  headers_conditional(p, &file);
  if (!file.skip_depth && (header = headers_included(p, &quoted)) != NULL)
   headers_queue(look, headers_find(look->ask, name, header, quoted));
 }
 fclose(file.fp);
 return 0;
}

/** headers_of_the_command - Queue what -include and -imacros name. */
static void headers_of_the_command(HeadersLook *look)
{
 const char *name;
 size_t k;
 int at;

 for (k = 0; k < HEADERS_COUNT(headers_file_options); k++)
  for (at = 0; (name = headers_option(look->ask, &at, headers_file_options[k], 0)) != NULL; )
   headers_queue(look, headers_find(look->ask, "", name, 1));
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
  free(look->names[i]);
 free(look->names);
 free(look->read);
}

/** wpe_headers_look - See we_headers.h. */
int wpe_headers_look(const char *source, const WpeHeadersAsk *ask, unsigned long long *states)
{
 HeadersLook look;
 int i, saved, unread = 0;

 memset(&look, 0, sizeof look);
 look.ask = ask;
 headers_queue(&look, wpe_fmt_dup("%s", source));
 headers_of_the_command(&look);
 for (i = 0; i < look.n; i++)
 {
  /* The source was saved by the build that asks; what it includes is saved
     here, before it is read: a save may put a new file under the name.  A
     file saved here is read again although it was read under another name
     before; saved once, it has no edits left, so the look ends. */
  saved = i ? ask->save(ask->who, look.names[i]) : 0;
  if (saved < 0)
   break;
  if (headers_read_before(&look, look.names[i]) && !saved)
   continue;
  if (i)
   headers_add_state(look.names[i], states);
  unread += headers_scan_file(&look, look.names[i]);
 }
 headers_look_end(&look);
 return unread;
}
