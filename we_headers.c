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
#define HEADERS_LAST       4               /* the characters that tell a raw string: u8R and one before */
#define HEADERS_NONE       (-1)            /* no entry of a list */

#define HEADERS_DIRECTIVE_LETTERS "abcdefghijklmnopqrstuvwxyz_"
#define HEADERS_DIGITS "0123456789"
#define HEADERS_NAME_LETTERS HEADERS_DIRECTIVE_LETTERS "ABCDEFGHIJKLMNOPQRSTUVWXYZ" HEADERS_DIGITS
#define HEADERS_JOIN_BLANKS " \t\r\v\f"     /* what may stand between a "\" and the line's end */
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
/* The long spellings of the options the look reads.  Each takes its value
   behind a "=" or in the next word. */
static const struct {
 const char *name, *as;
} headers_long_options[] = {
 { "--include-directory", "-I" }, { "--include-directory-after", "-idirafter" },
 { "--include", "-include" }, { "--imacros", "-imacros" }, { "--define-macro", "-D" }
};
/* The words that only say who gets the next one. */
static const char *const headers_handing[] = { "-Xpreprocessor", "-Xclang" };
#define HEADERS_HANDED    "-Wp,"                /* its parts, parted by commas, are words */
/* How far the words of a command are followed.  What lies beyond leaves a
   doubt, so the source is compiled. */
#define HEADERS_SAID_DEPTH 8                    /* response files inside one another    */
#define HEADERS_SAID_MAX   10000                /* words, those of response files too   */
#define HEADERS_SAID_BYTES WPE_READ_CONFIG_MAX  /* all the response files of a command  */
/* The names a "..." text of a macro ends in when it is a header's. */
static const char *const headers_suffixes[] = { ".h", ".hh", ".hpp", ".hxx", ".inc" };
/* The directives that read a file. */
#define HEADERS_NEXT "include_next"
static const char *const headers_reading[] = { "include", HEADERS_NEXT, "import", "embed" };
#define HEADERS_COUNT(list) (sizeof (list) / sizeof (list)[0])

/* Finds the entries of a list by a number made of what they are called.  The
   entry i of the list is the slot i here. */
typedef struct {
 unsigned long long key;
 int next;                     /* the next slot of the same chain, or HEADERS_NONE */
} HeadersSlot;

typedef struct {
 HeadersSlot *slots;
 int n, room;
 int *first;                   /* where each chain begins; as many as there is room for slots */
} HeadersIndex;

/* A header an include line leads to.  One of an installed package only gives
   its state; so does a response file, whose edits are saved as a header's. */
typedef struct {
 int name;
 int package;
 int words;
} HeadersEdge;

typedef struct {
 HeadersEdge *list;
 int n, room;
 int system;                   /* a header of the system or of a package is among them */
} HeadersEdges;

/* What a command may still cost before its words are left alone. */
typedef struct {
 int words;
 size_t bytes;
 HeadersEdges *edges;          /* receives the response files */
 int answered;                 /* their folder answered just now */
} HeadersSaying;

/* Texts: macros that include lines name, or the words of the command. */
typedef struct {
 const char **list;
 int n, room;
} HeadersWants;

/* A name headers are met under, and what the file there was when it was read. */
typedef struct {
 const char *name;
 int asked;                    /* the save was asked about it                      */
 int state_round, text_round;  /* the rounds its state and its text were read in   */
 int look;                     /* the last look that followed it                   */
 int object;                   /* the file, or HEADERS_NONE when there is none     */
 int silent;                   /* on a mount that does not answer                  */
 int doubt;                    /* its text could not be read or followed           */
 unsigned long long mark;      /* a number made of its name and its state          */
 HeadersEdges edges;
 HeadersWants wants;
} HeadersName;

/* A file in a folder.  The folder counts, as "name" is looked for beside the
   file: a link to a header in another folder may include others.  So does what
   it is called there: the sum of a look would hang on which of two names was
   met first. */
typedef struct {
 unsigned long long device, number, folder_device, folder_number;
 unsigned long long called;    /* a number made of its name in the folder */
 int look;                     /* the last look that met it */
} HeadersObject;

typedef struct {
 const char *name;
 int silent, there;
 int package;                  /* 1, 0, or HEADERS_NONE while nobody asked */
 unsigned long long device, number;
} HeadersFolder;

/* A macro that may stand for a header. */
typedef struct {
 const char *name, *text;
 int owner, round;             /* the file that defines it, and the round it was read in */
} HeadersDefine;

/* A macro an include line of this look names, and the file that line is in. */
typedef struct {
 const char *name, *from;
} HeadersWant;

/* What the looks of one build know.  A header is read once and not once for
   each source: three thousand sources with five hundred headers each took
   more than a minute.  Lists and not a call per include: headers include
   each other, and a long chain of them would use up the open files and the
   stack. */
struct WpeHeadersKnown {
 unsigned long long words;     /* the compile this was read for                    */
 int round;                    /* one more after a save: what was read is read again */
 int look;                     /* the number of the look at work                   */
 int doubt;                    /* something was not found out                      */
 int news;                     /* a file was followed since the macros were paired */
 HeadersName *names;           /* the first one is the command line                */
 HeadersObject *objects;
 HeadersFolder *folders;
 HeadersDefine *defines;
 HeadersWant *wants;
 int names_room, objects_room, folders_room, defines_room, wants_room;
 HeadersIndex by_name, by_object, by_folder, by_macro, by_want;
 HeadersEdges queue;           /* the headers of the look, in the order they were met */
 HeadersWants said;            /* the words the compiler acts on                     */
 int packaged;                 /* this look met a header of the system or a package  */
 char **texts;                 /* every text the lists point at                    */
 int texts_n, texts_room;
};
#define HEADERS_COMMAND 0      /* the entry of names that stands for the command line */

/* Where one file's reading stands. */
typedef struct {
 FILE *fp;
 int ahead;                    /* the character read too many, or HEADERS_NONE_AHEAD */
 int blanks;                   /* the blanks behind a "\" that still have to be given */
 char line[HEADERS_LINE_ROOM]; /* the line in hand, without its comments             */
 size_t n;
 char last[HEADERS_LAST];      /* the line's last characters, whatever its length    */
 int in_number;                /* the character before belongs to a number           */
 int doubt;                    /* the text may hide what the compiler sees           */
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

/**
 * headers_joined - Does the line go on in the next one?
 * @file: behind a "\".
 *
 * The compiler joins them with blanks behind the "\" too.  Blanks with no
 * line's end behind them are given again by headers_char.
 */
static int headers_joined(HeadersFile *file)
{
 int c;

 while ((c = getc_unlocked(file->fp)) != EOF && c && strchr(HEADERS_JOIN_BLANKS, c))
  file->blanks++;
 if (c == '\n')
 {
  file->blanks = 0;
  return 1;
 }
 if (c != EOF)
  ungetc(c, file->fp);
 return 0;
}

/** headers_char - The next character; a line that ends in a "\" goes on in the next. */
static int headers_char(HeadersFile *file)
{
 int c = file->ahead;

 file->ahead = HEADERS_NONE_AHEAD;
 if (c != HEADERS_NONE_AHEAD)
  return c;
 if (file->blanks > 0)
 {
  file->blanks--;
  return ' ';
 }
 while ((c = getc_unlocked(file->fp)) == '\\')
  if (!headers_joined(file))
   return c;
 return c;
}

/** headers_put - Keep @c in the line; what is longer than an include is dropped. */
static void headers_put(HeadersFile *file, int c)
{
 memmove(file->last, file->last + 1, HEADERS_LAST - 1);
 file->last[HEADERS_LAST - 1] = (char)c;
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

/** headers_in_name - Is @c a character of a name or a number? */
static int headers_in_name(int c)
{
 return c && strchr(HEADERS_NAME_LETTERS, c) != NULL;
}

/** headers_raw_begins - Is the quote behind the line in hand one of R"(...)"? */
static int headers_raw_begins(const HeadersFile *file)
{
 const char *r = file->last + HEADERS_LAST - 1, *start = r;

 if (*r != 'R')
  return 0;
 if (r[-1] == '8' && r[-2] == 'u')
  start = r - 2;
 else if (r[-1] && strchr("uUL", r[-1]))
  start = r - 1;
 return !headers_in_name(start[-1]);
}

/**
 * headers_raw - Read a raw string to its end, over all its lines.
 * @file: behind its quote.
 *
 * What the user gets: a help text that holds a slash and a star in such a
 * string hides no include line below it.  One that never ends was none to
 * the compiler, and leaves a doubt.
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
 file->doubt = 1;
}

/** headers_directive - What stands behind the line's # (or %:, its other spelling), or NULL. */
static char *headers_directive(HeadersFile *file)
{
 char *p = file->line;

 file->line[file->n] = '\0';
 while (isspace((unsigned char)*p))
  p++;
 if (*p != '#' && strncmp(p, "%:", 2))
  return NULL;
 for (p += *p == '#' ? 1 : 2; isspace((unsigned char)*p); p++)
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
 * headers_parts_digits - Is @c the ' between the digits of 1'000?
 *
 * Follows the numbers of the line too: to be asked for each character.
 */
static int headers_parts_digits(HeadersFile *file, int c)
{
 int parts = c == '\'' && file->in_number;

 if (!headers_in_name(c))
  file->in_number = parts;
 else if (!file->in_number)
  file->in_number = strchr(HEADERS_DIGITS, c) && !headers_in_name(file->last[HEADERS_LAST - 1]);
 return parts;
}

/** headers_line_begin - Take the next line in hand, empty. */
static void headers_line_begin(HeadersFile *file)
{
 file->n = 0;
 file->in_number = 0;
 memset(file->last, 0, sizeof file->last);
}

/**
 * headers_line - Read the next line, its comments and its joins taken out.
 * Return: 0 at the end of the file.
 */
static int headers_line(HeadersFile *file)
{
 int c, parts;

 headers_line_begin(file);
 while ((c = headers_char(file)) != EOF && c != '\n')
 {
  if (c == '/' && headers_comment(file))
   c = ' ';
  parts = headers_parts_digits(file, c);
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
  if (c == '"' || (c == '\'' && !parts))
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

/* -------------------------------------------------------------- lists ---- */

/**
 * headers_grown - Room for one more in a list.
 * @known: told of a doubt when memory ran out; @list: its entries, @n of them
 * in *@room places of @size bytes.
 * Return: the list, which may have moved, or NULL with the old one as it was.
 */
static void *headers_grown(WpeHeadersKnown *known, void *list, int n, int *room, size_t size)
{
 int more = *room ? 2 * *room : HEADERS_FIRST_ROOM;
 void *grown;

 if (n < *room)
  return list;
 if ((grown = realloc(list, size * (size_t)more)) == NULL)
  known->doubt = 1;
 else
  *room = more;
 return grown;
}

/** headers_text - Keep @text until the looks are forgotten; it is the list's, NULL stays NULL. */
static const char *headers_text(WpeHeadersKnown *known, char *text)
{
 char **texts;

 if (!text)
 {
  known->doubt = 1;
  return NULL;
 }
 texts = headers_grown(known, known->texts, known->texts_n, &known->texts_room, sizeof *texts);
 if (!texts)
 {
  free(text);
  return NULL;
 }
 known->texts = texts;
 return texts[known->texts_n++] = text;
}

/**
 * headers_find - The next entry called @key.
 * @after: the entry found before, or HEADERS_NONE for the first.
 * Return: its number, or HEADERS_NONE.
 */
static int headers_find(const HeadersIndex *index, unsigned long long key, int after)
{
 int i;

 if (!index->n)
  return HEADERS_NONE;
 i = after == HEADERS_NONE ? index->first[key & (unsigned)(index->room - 1)] : index->slots[after].next;
 while (i != HEADERS_NONE && index->slots[i].key != key)
  i = index->slots[i].next;
 return i;
}

/** headers_chain - Put the slot @i at the head of its chain. */
static void headers_chain(HeadersIndex *index, int i)
{
 int *first = &index->first[index->slots[i].key & (unsigned)(index->room - 1)];

 index->slots[i].next = *first;
 *first = i;
}

/** headers_unchain - Begin every chain anew, with none in it. */
static void headers_unchain(HeadersIndex *index)
{
 int i;

 for (i = 0; i < index->room; i++)
  index->first[i] = HEADERS_NONE;
}

/** headers_index_widen - Room for more slots, and chains as short as before.  Return: 0 without memory. */
static int headers_index_widen(WpeHeadersKnown *known, HeadersIndex *index)
{
 int i, room = index->room;
 HeadersSlot *slots = headers_grown(known, index->slots, index->n, &room, sizeof *slots);
 int *first;

 if (!slots)
  return 0;
 index->slots = slots;
 if ((first = realloc(index->first, sizeof *first * (size_t)room)) == NULL)
 {
  known->doubt = 1;
  return 0;
 }
 index->first = first;
 index->room = room;
 headers_unchain(index);
 for (i = 0; i < index->n; i++)
  headers_chain(index, i);
 return 1;
}

/** headers_index_add - Number a new entry called @key.  Return: 0 without memory. */
static int headers_index_add(WpeHeadersKnown *known, HeadersIndex *index, unsigned long long key)
{
 if (index->n == index->room && !headers_index_widen(known, index))
  return 0;
 index->slots[index->n].key = key;
 headers_chain(index, index->n++);
 return 1;
}

/** headers_index_end - Free an index. */
static void headers_index_end(HeadersIndex *index)
{
 free(index->slots);
 free(index->first);
}

/** headers_edge_add - Put a header at the end of a list. */
static void headers_edge_add(WpeHeadersKnown *known, HeadersEdges *edges, HeadersEdge edge)
{
 HeadersEdge *list = headers_grown(known, edges->list, edges->n, &edges->room, sizeof *list);

 if (!list)
  return;
 edges->list = list;
 list[edges->n++] = edge;
}

/** headers_key - The number a name is found by. */
static unsigned long long headers_key(const char *name)
{
 return wpe_progname_hash(WPE_HASH_START, name);
}

/** headers_name - The entry of the name @text, made when it is new; HEADERS_NONE without memory. */
static int headers_name(WpeHeadersKnown *known, const char *text)
{
 unsigned long long key = headers_key(text);
 int i = HEADERS_NONE;
 HeadersName *names;
 const char *kept;

 while ((i = headers_find(&known->by_name, key, i)) != HEADERS_NONE)
  if (!strcmp(known->names[i].name, text))
   return i;
 names = headers_grown(known, known->names, known->by_name.n, &known->names_room, sizeof *names);
 if (!names)
  return HEADERS_NONE;
 known->names = names;
 if ((kept = headers_text(known, wpe_fmt_dup("%s", text))) == NULL ||
     !headers_index_add(known, &known->by_name, key))
  return HEADERS_NONE;
 i = known->by_name.n - 1;
 memset(&names[i], 0, sizeof names[i]);
 names[i].name = kept;
 return i;
}

/* ------------------------------------------------- where a name leads ---- */

/** headers_folder_look - Say what the new entry @folder is. */
static void headers_folder_look(HeadersFolder *folder)
{
 WpeSeen seen;

 folder->package = HEADERS_NONE;
 if ((folder->silent = wpe_read_path_silent(folder->name)) != 0)
  return;
 folder->there = !wpe_seen_look_name(folder->name, 1, &seen) &&
                 wpe_seen_object_key(&seen, &folder->device, &folder->number);
}

/** headers_folder - The entry of the folder @name of @len bytes, or NULL without memory. */
static HeadersFolder *headers_folder(WpeHeadersKnown *known, const char *name, size_t len)
{
 HeadersFolder *folders;
 char *text = wpe_fmt_dup_bytes(name, len);
 unsigned long long key = text ? headers_key(text) : 0;
 int i = HEADERS_NONE;

 while (text && (i = headers_find(&known->by_folder, key, i)) != HEADERS_NONE)
  if (!strcmp(known->folders[i].name, text))
  {
   free(text);
   return &known->folders[i];
  }
 if ((name = headers_text(known, text)) == NULL)
  return NULL;
 folders = headers_grown(known, known->folders, known->by_folder.n, &known->folders_room, sizeof *folders);
 if (!folders)
  return NULL;
 known->folders = folders;
 if (!headers_index_add(known, &known->by_folder, key))
  return NULL;
 i = known->by_folder.n - 1;
 memset(&folders[i], 0, sizeof folders[i]);
 folders[i].name = name;
 headers_folder_look(&folders[i]);
 return &folders[i];
}

/** headers_folder_of - The folder the file @path is named in. */
static HeadersFolder *headers_folder_of(WpeHeadersKnown *known, const char *path)
{
 const char *slash = strrchr(path, '/');

 if (!slash)
  return headers_folder(known, ".", 1);
 return headers_folder(known, path, slash == path ? 1 : (size_t)(slash - path));
}

/** What stands under a path. */
enum { HEADERS_NOTHING, HEADERS_SOMETHING, HEADERS_SILENT };

/**
 * headers_look_at - Look what is under @path; @file receives it.
 *
 * A mount that does not answer is left alone, wherever the path or a link in
 * it goes there: the editor would sleep with every window's text.
 */
static int headers_look_at(WpeHeadersKnown *known, const char *path, WpeSeen *file)
{
 const HeadersFolder *folder = headers_folder_of(known, path);

 if (!folder || folder->silent)
  return HEADERS_SILENT;
 if (!folder->there)
  return HEADERS_NOTHING;
 if (wpe_read_mount_silent(path))
  return HEADERS_SILENT;
 if (wpe_seen_look_name(path, 0, file))
  return HEADERS_NOTHING;
 if (wpe_seen_kind(file) != S_IFLNK)
  return HEADERS_SOMETHING;
 if (wpe_read_path_silent(path))
  return HEADERS_SILENT;
 return wpe_seen_look_name(path, 1, file) ? HEADERS_NOTHING : HEADERS_SOMETHING;
}

/** headers_there - Is there a file to include under @path?  Silence leaves a doubt. */
static int headers_there(WpeHeadersKnown *known, const char *path)
{
 WpeSeen file;
 int what = headers_look_at(known, path, &file);

 if (what == HEADERS_SILENT)
  known->doubt = 1;
 return what == HEADERS_SOMETHING && !S_ISDIR(wpe_seen_kind(&file));
}

/* ------------------------------------------- what the command says ---- */

/** headers_said_add - Put @word behind the words the compiler acts on. */
static void headers_said_add(WpeHeadersKnown *known, const char *word)
{
 HeadersWants *said = &known->said;
 const char *copy = headers_text(known, wpe_fmt_dup("%s", word)), **list;

 if (!copy ||
     (list = headers_grown(known, said->list, said->n, &said->room, sizeof *list)) == NULL)
  return;
 said->list = list;
 list[said->n++] = copy;
}

/** headers_said_long - Say a long spelling as the short one.  Return: 0 when @word is none. */
static int headers_said_long(WpeHeadersKnown *known, const char *word)
{
 size_t k, len;

 for (k = 0; k < HEADERS_COUNT(headers_long_options); k++)
 {
  len = strlen(headers_long_options[k].name);
  if (strncmp(word, headers_long_options[k].name, len) || (word[len] && word[len] != '='))
   continue;
  headers_said_add(known, headers_long_options[k].as);
  if (word[len])
   headers_said_add(known, word + len + 1);
  return 1;
 }
 return 0;
}

/** headers_hands_on - Does @word only say who gets the next one? */
static int headers_hands_on(const char *word)
{
 size_t k;

 for (k = 0; k < HEADERS_COUNT(headers_handing); k++)
  if (!strcmp(word, headers_handing[k]))
   return 1;
 return 0;
}

/**
 * headers_response_word - Cut the next word out of a response file's text.
 * @at: where to go on, moved behind it.
 *
 * As gcc reads it: blanks part the words, quotes keep blanks in one, and a "\"
 * gives the character behind it.
 * Return: the word, or NULL when there is no more.
 */
static char *headers_response_word(char **at)
{
 char *in = *at, *out, *word, quote = 0;

 while (isspace((unsigned char)*in))
  in++;
 if (!*in)
  return NULL;
 for (word = out = in; *in && (quote || !isspace((unsigned char)*in)); in++)
  if (*in == '\\' && in[1])
   *out++ = *++in;
  else if (quote && *in == quote)
   quote = 0;
  else if (!quote && (*in == '"' || *in == '\''))
   quote = *in;
  else
   *out++ = *in;
 *at = *in ? in + 1 : in;
 *out = '\0';
 return word;
}

static void headers_say(WpeHeadersKnown *known, HeadersSaying *saying, const char *word, int depth);

/**
 * headers_response - Say the words of the response file @path.
 *
 * The file counts as a header of the command, so its own change compiles
 * again.  One that cannot be read whole, within the bounds, leaves a doubt.
 * Its mount is asked now: one that died in the second since it last answered
 * would hold the editor.
 * Return: 0 when there is none: the word stays as written.
 */
static int headers_response(WpeHeadersKnown *known, HeadersSaying *saying, const char *path, int depth)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("response file", saying->bytes);
 HeadersEdge edge = { HEADERS_NONE, 0, 1 };
 WpeReadOutcome o;
 WpeSeen file;
 char *text = NULL, *at, *word;
 size_t len;
 int what;

 if ((edge.name = headers_name(known, path)) != HEADERS_NONE)
  headers_edge_add(known, saying->edges, edge);
 if (!saying->answered)
  (void)wpe_read_path_silent_asked(path);     /* the looks behind it take this answer */
 if ((what = headers_look_at(known, path, &file)) == HEADERS_NOTHING)
  return 0;
 if (what == HEADERS_SOMETHING && depth < HEADERS_SAID_DEPTH)
  text = wpe_read_text(path, &ask, &len, &o);
 if (!text)
 {
  known->doubt = 1;
  return 1;
 }
 saying->bytes -= len;
 for (at = text; (word = headers_response_word(&at)) != NULL; )
  headers_say(known, saying, word, depth + 1);
 free(text);
 return 1;
}

/** headers_say_parts - Say each of the parts of @list, which commas part. */
static void headers_say_parts(WpeHeadersKnown *known, HeadersSaying *saying, const char *list, int depth)
{
 char *parts = wpe_fmt_dup("%s", list), *part, *next;

 if (!parts)
  known->doubt = 1;
 for (part = parts; part; part = next)
 {
  if ((next = strchr(part, ',')) != NULL)
   *next++ = '\0';
  headers_say(known, saying, part, depth);
 }
 free(parts);
}

/**
 * headers_say - Turn a word of the command into the words the compiler acts on.
 * @saying: what is left of the bounds; @depth: of the response files around it.
 */
static void headers_say(WpeHeadersKnown *known, HeadersSaying *saying, const char *word, int depth)
{
 if (saying->words <= 0)
 {
  known->doubt = 1;
  return;
 }
 saying->words--;
 if (word[0] == '@' && word[1] && headers_response(known, saying, word + 1, depth))
  return;
 if (!strncmp(word, HEADERS_HANDED, strlen(HEADERS_HANDED)))
  headers_say_parts(known, saying, word + strlen(HEADERS_HANDED), depth);
 else if (!headers_hands_on(word) && !headers_said_long(known, word))
  headers_said_add(known, word);
}

/**
 * headers_option - The next value of an option in the compile's words.
 * @known: holds the words; @at: where to go on, 0 at first, moved on; @option:
 * its name, the value behind it or in the next word.
 * Return: the value, or NULL when there is no more.
 */
static const char *headers_option(const WpeHeadersKnown *known, int *at, const char *option)
{
 size_t len = strlen(option);

 while (*at < known->said.n)
 {
  const char *word = known->said.list[(*at)++];

  if (strncmp(word, option, len))
   continue;
  if (word[len])
   return word + len;
  if (*at < known->said.n)
   return known->said.list[(*at)++];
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
static char *headers_next_folder(const WpeHeadersKnown *known, HeadersAt *at, int quoted)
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
  else if ((value = headers_option(known, &at->at, headers_places[at->place].name)) != NULL)
   return wpe_fmt_dup("%s", value);
 }
 return NULL;
}

/**
 * headers_of_package - Does @path, a folder that answers, hold the headers of
 * an installed package?
 *
 * They would be read by the thousand.  A folder of a colleague is none,
 * though the user cannot write in it: his edits are compiled too.
 */
static int headers_of_package(WpeHeadersKnown *known, const char *path)
{
 HeadersFolder *folder = headers_folder(known, path, strlen(path));
 struct stat st;

 if (!folder)
  return 0;
 if (folder->package == HEADERS_NONE)
  folder->package = path[0] == '/' && access(path, W_OK) != 0 &&
                    stat(path, &st) == 0 && st.st_uid == 0;
 return folder->package;
}

/** headers_edge_to - Put the header under @path at the end of @edges. */
static void headers_edge_to(WpeHeadersKnown *known, HeadersEdges *edges, const char *path, int package)
{
 HeadersEdge edge = { HEADERS_NONE, package, 0 };

 edges->system |= package;
 edge.name = headers_name(known, path);
 if (edge.name != HEADERS_NONE)
  headers_edge_add(known, edges, edge);
}

/** headers_same_folder - Do two names lead to one folder that is there? */
static int headers_same_folder(WpeHeadersKnown *known, const char *a, const char *b)
{
 const HeadersFolder *folder = headers_folder(known, a, strlen(a));
 HeadersFolder first;

 if (!folder || !folder->there)
  return 0;
 first = *folder;                 /* the next one may move the list */
 folder = headers_folder(known, b, strlen(b));
 return folder && folder->there && folder->device == first.device && folder->number == first.number;
}

/** headers_named_again - Is @folder one of those the search has still before it at @at? */
static int headers_named_again(WpeHeadersKnown *known, const char *folder, int quoted, HeadersAt at)
{
 char *next;
 int same = 0;

 while (!same && (next = headers_next_folder(known, &at, quoted)) != NULL)
 {
  same = headers_same_folder(known, folder, next);
  free(next);
 }
 return same;
}

/**
 * headers_in_folders - Look for @name in the folders the compile searches.
 * @at: where the search stands, moved behind the folder that ends it.
 * @edges: receives the file.
 *
 * A folder of -I that is also one of -isystem, or one the compiler searches
 * by itself (/usr/local/include), has only its later place: a file there does
 * not end the search, and the one behind it is looked at too.
 * Return: 0 when no more folder has one.
 */
static int headers_in_folders(WpeHeadersKnown *known, const WpeHeadersAsk *ask, const char *name,
                              int quoted, HeadersAt *at, HeadersEdges *edges)
{
 char *folder, *path;
 int found = 0, ends = 0, package;

 while (!ends && (folder = headers_next_folder(known, at, quoted)) != NULL)
 {
  path = wpe_fmt_dup("%s/%s", folder, name);
  if (path && headers_there(known, path))
  {
   package = headers_of_package(known, folder);
   headers_edge_to(known, edges, path, package);
   found = 1;
   ends = !package && !headers_named_again(known, folder, quoted, *at);
  }
  free(path);
  free(folder);
 }
 return found;
}

/** headers_beside - Look for @name next to @file, which includes it; as headers_in_folders. */
static int headers_beside(WpeHeadersKnown *known, const char *file, const char *name, HeadersEdges *edges)
{
 const char *slash = strrchr(file, '/');
 char *path = wpe_fmt_dup("%.*s%s", slash ? (int)(slash - file + 1) : 0, file, name);
 int there = path && headers_there(known, path);

 if (there)
  headers_edge_to(known, edges, path, 0);
 free(path);
 return there;
}

/**
 * headers_find_one - Find the file an include line means.
 * @from: the file the line is in; @name: the name; @quoted: 1 for "name";
 * @edges: receives it.
 *
 * As the compiler looks: "name" beside the file first, then the folders.
 * "name" found nowhere stays as written; <name> is the system's then.
 */
static void headers_find_one(WpeHeadersKnown *known, const WpeHeadersAsk *ask, const char *from,
                             const char *name, int quoted, HeadersEdges *edges)
{
 HeadersAt at = { 0, 0, NULL };

 if (name[0] != '/' &&
     ((quoted && headers_beside(known, from, name, edges)) ||
      headers_in_folders(known, ask, name, quoted, &at, edges)))
  return;
 if (quoted || name[0] == '/')
  headers_edge_to(known, edges, name, 0);
 else
  edges->system = 1;           /* one of the compiler's own folders has it */
}

/**
 * headers_find_every - Find each file an include_next line may mean.
 *
 * Which one it is hangs on the folder the header with the line was found in:
 * all of them are looked at.
 */
static void headers_find_every(WpeHeadersKnown *known, const WpeHeadersAsk *ask, const char *from,
                               const char *name, HeadersEdges *edges)
{
 HeadersAt at = { 0, 0, NULL };

 (void)headers_beside(known, from, name, edges);
 while (headers_in_folders(known, ask, name, 1, &at, edges))
  ;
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

/* --------------------------------------------------------- one header ---- */

/**
 * headers_macro - The macro @text begins with.
 *
 * What a macro with arguments stands for is the compiler's to know: one leaves
 * a doubt.
 * Return: its name, or NULL when there is none.
 */
static const char *headers_macro(WpeHeadersKnown *known, const char *text)
{
 size_t len = strspn(text, HEADERS_NAME_LETTERS);
 const char *behind = text + len;

 while (isspace((unsigned char)*behind))
  behind++;
 if (len && *behind == '(')
  known->doubt = 1;
 return len ? headers_text(known, wpe_fmt_dup_bytes(text, len)) : NULL;
}

/** headers_want - Note that an include line of the file @wants belongs to names the macro @target. */
static void headers_want(WpeHeadersKnown *known, HeadersWants *wants, const char *target)
{
 const char *name = headers_macro(known, target), **list;

 if (!name ||
     (list = headers_grown(known, wants->list, wants->n, &wants->room, sizeof *list)) == NULL)
  return;
 wants->list = list;
 list[wants->n++] = name;
}

/**
 * headers_define - Note a macro that may stand for a header.
 * @owner: the file that defines it; @name: its name, then its text behind @gap.
 */
static void headers_define(WpeHeadersKnown *known, int owner, const char *name, const char *gap)
{
 size_t len = strspn(name, HEADERS_NAME_LETTERS);
 const char *text = name + len;
 HeadersDefine define, *defines;

 if (!len || !*text || !strchr(gap, *text))
  return;
 while (*text && strchr(gap, *text))
  text++;
 if (*text != '"' && *text != '<' && !headers_in_name(*text))
  return;
 define.name = headers_text(known, wpe_fmt_dup_bytes(name, len));
 define.text = headers_text(known, wpe_fmt_dup("%s", text));
 define.owner = owner;
 define.round = known->names[owner].text_round;
 defines = headers_grown(known, known->defines, known->by_macro.n, &known->defines_room, sizeof *defines);
 if (!defines)
  return;
 known->defines = defines;
 if (define.name && define.text && headers_index_add(known, &known->by_macro, headers_key(define.name)))
  defines[known->by_macro.n - 1] = define;
}

/** headers_follow - Note what the directive @p of the file @i reads or defines. */
static void headers_follow(WpeHeadersKnown *known, const WpeHeadersAsk *ask, int i, const char *p,
                           HeadersEdges *edges, HeadersWants *wants)
{
 const char *target = headers_target(p), *from = known->names[i].name;
 char *name;
 int quoted;

 if (!target)
 {
  if (headers_is(p, "define"))
   headers_define(known, i, headers_behind(p), " \t");
  return;
 }
 if ((name = headers_quoted_name(target, &quoted)) == NULL)
  headers_want(known, wants, target);
 else if (headers_is(p, HEADERS_NEXT))
  headers_find_every(known, ask, from, name, edges);
 else
  headers_find_one(known, ask, from, name, quoted, edges);
 free(name);
}

/** headers_file_begin - Begin to read @fp, behind the mark that stands before its first line. */
static void headers_file_begin(HeadersFile *file, FILE *fp)
{
 const char *bom = HEADERS_BOM;

 file->fp = fp;
 file->blanks = file->doubt = file->if_depth = file->skip_depth = 0;
 file->ahead = HEADERS_NONE_AHEAD;
 while (*bom && (file->ahead = headers_char(file)) == (unsigned char)*bom)
 {
  file->ahead = HEADERS_NONE_AHEAD;
  bom++;
 }
}

/**
 * headers_scan_file - Note what the file @i includes and defines.
 *
 * A header that is missing is the compiler's to report.  One that is there
 * and cannot be read (a pipe, a device, no permission) leaves a doubt, so the
 * build runs and the compiler says what is wrong with it.  So does an include
 * line too long to be kept.
 */
static void headers_scan_file(WpeHeadersKnown *known, const WpeHeadersAsk *ask, int i,
                              HeadersEdges *edges, HeadersWants *wants)
{
 WpeReadAsk scan = WPE_READ_ASK_SCAN("header");
 WpeReadOutcome o;
 HeadersFile file;
 FILE *fp;
 const char *p;

 if ((fp = wpe_read_stream_open(known->names[i].name, &scan, &o)) == NULL)
 {
  known->doubt |= !wpe_read_outcome_missing(&o);
  return;
 }
 headers_file_begin(&file, fp);
 while (headers_line(&file))
 {
  if ((p = headers_directive(&file)) == NULL)
   continue;
  headers_conditional(p, &file);
  if (file.skip_depth)
   continue;
  if (headers_target(p) && file.n == sizeof file.line - 1)
   file.doubt = 1;
  headers_follow(known, ask, i, p, edges, wants);
 }
 known->doubt |= file.doubt;
 fclose(fp);
}

/**
 * headers_of_the_command - Note what -include and -imacros name, and what -D defines.
 *
 * The command's words are said anew, as a save may have written a response
 * file.
 */
static void headers_of_the_command(WpeHeadersKnown *known, const WpeHeadersAsk *ask, HeadersEdges *edges)
{
 HeadersSaying saying = { HEADERS_SAID_MAX, HEADERS_SAID_BYTES, edges, ask->answered };
 const char *value;
 size_t k;
 int at;

 known->said.n = 0;
 for (at = 0; at < ask->nwords; at++)
  if (ask->words[at])
   headers_say(known, &saying, ask->words[at], 0);
 for (k = 0; k < HEADERS_COUNT(headers_file_options); k++)
  for (at = 0; (value = headers_option(known, &at, headers_file_options[k])) != NULL; )
   headers_find_one(known, ask, "", value, 1, edges);
 for (at = 0; (value = headers_option(known, &at, "-D")) != NULL; )
  headers_define(known, HEADERS_COMMAND, value, "=");
}

/** headers_text_read - Read what the file @i includes, unless this round did. */
static void headers_text_read(WpeHeadersKnown *known, const WpeHeadersAsk *ask, int i)
{
 HeadersEdges edges = { NULL, 0, 0, 0 };
 HeadersWants wants = { NULL, 0, 0 };
 HeadersName *name = &known->names[i];
 int doubt = known->doubt;

 if (name->text_round == known->round)
  return;
 name->text_round = known->round;
 known->doubt = 0;
 if (i == HEADERS_COMMAND)
  headers_of_the_command(known, ask, &edges);
 else
  headers_scan_file(known, ask, i, &edges, &wants);
 name = &known->names[i];         /* the names it includes may have moved the list */
 free(name->edges.list);
 free(name->wants.list);
 name->edges = edges;
 name->wants = wants;
 name->doubt = known->doubt;
 known->doubt = doubt;
}

/** headers_called - What the file @path is called in its folder. */
static const char *headers_called(const char *path)
{
 const char *slash = strrchr(path, '/');

 return slash ? slash + 1 : path;
}

/** headers_object_same - Are two entries one file under one name of a folder? */
static int headers_object_same(const HeadersObject *a, const HeadersObject *b)
{
 return a->device == b->device && a->number == b->number && a->called == b->called &&
        a->folder_device == b->folder_device && a->folder_number == b->folder_number;
}

/** headers_object - The entry of @file, the one at @path in @folder; HEADERS_NONE without memory. */
static int headers_object(WpeHeadersKnown *known, const WpeSeen *file, const HeadersFolder *folder,
                          const char *path)
{
 HeadersObject object, *objects;
 unsigned long long key;
 int i = HEADERS_NONE;

 memset(&object, 0, sizeof object);
 if (!wpe_seen_object_key(file, &object.device, &object.number))
  return HEADERS_NONE;
 object.folder_device = folder->device;
 object.folder_number = folder->number;
 object.called = headers_key(headers_called(path));
 key = object.number ^ (object.folder_number << 1) ^ object.called;
 while ((i = headers_find(&known->by_object, key, i)) != HEADERS_NONE)
  if (headers_object_same(&known->objects[i], &object))
   return i;
 objects = headers_grown(known, known->objects, known->by_object.n, &known->objects_room, sizeof *objects);
 if (!objects)
  return HEADERS_NONE;
 known->objects = objects;
 if (!headers_index_add(known, &known->by_object, key))
  return HEADERS_NONE;
 objects[known->by_object.n - 1] = object;
 return known->by_object.n - 1;
}

/**
 * headers_mixed - Spread each bit of @mark over the whole number.
 *
 * The marks of a look are added.  A last digit that changes moves a hash by a
 * small step up or down, and the steps of two headers changed together could
 * cancel: the source would have counted as current.
 */
static unsigned long long headers_mixed(unsigned long long mark)
{
 mark ^= mark >> 30;
 mark *= 0xBF58476D1CE4E5B9ULL;
 mark ^= mark >> 27;
 mark *= 0x94D049BB133111EBULL;
 return mark ^ (mark >> 31);
}

/**
 * headers_mark - The number that stands for a header as it now is.
 * @name: its name; @folder: the folder it is in, or NULL when it is not there.
 *
 * The folder's own number and not its name, so that the same header gives one
 * number whichever way it was reached.
 */
static unsigned long long headers_mark(const char *name, const HeadersFolder *folder)
{
 char state[WPE_PATH_MSG_MAX];
 unsigned long long mark = WPE_HASH_START;

 if (!folder)
  return headers_mixed(wpe_progname_hash(mark, name));
 WPE_FMT_SHOWN(state, "%llu", folder->number);
 mark = wpe_progname_hash(mark, state);
 mark = wpe_progname_hash(mark, headers_called(name));
 wpe_startcmd_source_state(name, state, sizeof state);
 return headers_mixed(wpe_progname_hash(mark, state));
}

/** headers_state_read - Look what is under the name @i, unless this round did. */
static void headers_state_read(WpeHeadersKnown *known, int i)
{
 HeadersName *name = &known->names[i];
 HeadersFolder *folder;
 WpeSeen file;
 int what;

 if (name->state_round == known->round)
  return;
 name->state_round = known->round;
 what = headers_look_at(known, name->name, &file);
 name->silent = what == HEADERS_SILENT;
 name->object = HEADERS_NONE;
 folder = what == HEADERS_SOMETHING ? headers_folder_of(known, name->name) : NULL;
 if (folder)
  name->object = headers_object(known, &file, folder, name->name);
 name->mark = headers_mark(name->name, folder);
}

/* ----------------------------------------------------------- the look ---- */

/** headers_want_now - Look in this look for what the macro @name of the file @from stands for, once. */
static void headers_want_now(WpeHeadersKnown *known, const char *name, const char *from)
{
 unsigned long long key = wpe_progname_hash(headers_key(name), from);
 HeadersWant *wants;
 int i = HEADERS_NONE;

 while ((i = headers_find(&known->by_want, key, i)) != HEADERS_NONE)
  if (!strcmp(known->wants[i].name, name) && !strcmp(known->wants[i].from, from))
   return;
 wants = headers_grown(known, known->wants, known->by_want.n, &known->wants_room, sizeof *wants);
 if (!wants)
  return;
 known->wants = wants;
 if (!headers_index_add(known, &known->by_want, key))
  return;
 wants[known->by_want.n - 1].name = name;
 wants[known->by_want.n - 1].from = from;
}

/** headers_defined_now - Is the macro @define one of a file this look followed, as the file now is? */
static int headers_defined_now(const WpeHeadersKnown *known, const HeadersDefine *define)
{
 const HeadersName *owner = &known->names[define->owner];

 return owner->look == known->look && owner->text_round == define->round;
}

/** headers_queue_macros - Queue the headers of the include lines that name a macro. */
static void headers_queue_macros(WpeHeadersKnown *known, const WpeHeadersAsk *ask)
{
 int w, d, quoted;
 const char *macro;
 char *name;

 for (w = 0; w < known->by_want.n; w++)     /* a macro of a macro adds to them */
 {
  HeadersWant want = known->wants[w];
  unsigned long long key = headers_key(want.name);

  for (d = HEADERS_NONE; (d = headers_find(&known->by_macro, key, d)) != HEADERS_NONE; )
  {
   const HeadersDefine *define = &known->defines[d];

   if (strcmp(define->name, want.name) || !headers_defined_now(known, define))
    continue;
   if ((name = headers_quoted_name(define->text, &quoted)) != NULL)
    headers_find_one(known, ask, want.from, name, quoted, &known->queue);
   else if ((macro = headers_macro(known, define->text)) != NULL)
    headers_want_now(known, macro, want.from);
   free(name);
  }
 }
}

/** headers_name_of_a_header - The name in the text of a macro, when it is a header's. */
static char *headers_name_of_a_header(const char *text, int *quoted)
{
 char *name = headers_quoted_name(text, quoted);
 const char *dot;
 size_t k;

 if (!name || !*quoted)
  return name;
 dot = strrchr(name, '.');
 for (k = 0; dot && k < HEADERS_COUNT(headers_suffixes); k++)
  if (!strcmp(dot, headers_suffixes[k]))
   return name;
 free(name);
 return NULL;
}

/**
 * headers_queue_named - Queue every header a macro of this look names.
 *
 * A package's header may include what a macro of the user's names
 * (FT_CONFIG_OPTIONS_H), and its text is not read.
 */
static void headers_queue_named(WpeHeadersKnown *known, const WpeHeadersAsk *ask)
{
 int d, quoted;
 char *name;

 for (d = 0; d < known->by_macro.n; d++)
 {
  const HeadersDefine *define = &known->defines[d];

  if (!headers_defined_now(known, define) ||
      (name = headers_name_of_a_header(define->text, &quoted)) == NULL)
   continue;
  headers_find_one(known, ask, known->names[define->owner].name, name, quoted, &known->queue);
  free(name);
 }
}

/** headers_more - Is there a header @i to look at? */
static int headers_more(WpeHeadersKnown *known, const WpeHeadersAsk *ask, int i)
{
 if (i == known->queue.n && known->news && (known->by_want.n || known->packaged))
 {
  known->news = 0;
  headers_queue_macros(known, ask);
  if (known->packaged)
   headers_queue_named(known, ask);
 }
 return i < known->queue.n;
}

/** headers_expand - Queue what the file @i includes. */
static void headers_expand(WpeHeadersKnown *known, const WpeHeadersAsk *ask, int i)
{
 const HeadersName *name;
 int k;

 headers_text_read(known, ask, i);
 name = &known->names[i];
 known->names[i].look = known->look;     /* its macros count from here on */
 known->news = 1;
 known->packaged |= name->edges.system;
 known->doubt |= name->doubt;
 for (k = 0; k < name->edges.n; k++)
  headers_edge_add(known, &known->queue, name->edges.list[k]);
 for (k = 0; k < name->wants.n; k++)
  headers_want_now(known, name->wants.list[k], name->name);
}

/**
 * headers_met_before - Was this header met in this look already?
 *
 * The file and not the path: another way to its folder leads to the same file.
 * A file met for the first time is noted.
 */
static int headers_met_before(WpeHeadersKnown *known, HeadersEdge edge)
{
 HeadersName *name = &known->names[edge.name];
 int *look = &name->look, before;

 if (!edge.package && name->object != HEADERS_NONE)
  look = &known->objects[name->object].look;
 before = *look == known->look;
 *look = known->look;
 return before;
}

/**
 * headers_save - Have the edits of a header saved, before it is read.
 *
 * A save may put a new file under the name, and other names may lead to the
 * same one: everything is read again after it, by a look begun anew.  Asked
 * once for each name, so the looks end.  A response file that cannot be saved
 * or read, as its mount does not answer, ends the look.
 * Return: as the save.
 */
static int headers_save(WpeHeadersKnown *known, const WpeHeadersAsk *ask, HeadersEdge edge)
{
 HeadersName *name = &known->names[edge.name];
 int saved;

 if (name->silent && edge.words)
 {
  ask->silent(ask->who, name->name);
  return -1;
 }
 if (edge.package || name->silent || name->asked)
  return 0;
 name->asked = 1;
 if ((saved = ask->save(ask->who, name->name)) > 0)
  known->round++;
 return saved;
}

/** headers_look_begin - Begin a look at the file @source, with what the command line names. */
static void headers_look_begin(WpeHeadersKnown *known, const WpeHeadersAsk *ask, const char *source)
{
 known->look++;
 known->doubt = 0;
 known->packaged = 0;
 known->queue.n = 0;
 known->by_want.n = 0;
 headers_unchain(&known->by_want);
 headers_edge_to(known, &known->queue, source, 0);
 headers_expand(known, ask, HEADERS_COMMAND);
}

/**
 * headers_look_once - Look at @source and all it includes.
 * @states: receives the sum of what the headers are: in which order they were
 * met, or in which look they were read first, does not count.
 * Return: 0, or what the save of a header answered other than that: 1 when the
 * look is to be begun anew, -1 when it is over.
 */
static int headers_look_once(WpeHeadersKnown *known, const WpeHeadersAsk *ask, const char *source,
                             unsigned long long *states)
{
 int i, saved, any = 0;

 headers_look_begin(known, ask, source);
 for (i = 0; headers_more(known, ask, i); i++)
 {
  HeadersEdge edge = known->queue.list[i];

  /* The source, the first one, was saved by the build that asks. */
  headers_state_read(known, edge.name);
  saved = i ? headers_save(known, ask, edge) : 0;
  if (saved < 0)
   return saved;
  any |= saved;
  if (headers_met_before(known, edge))
   continue;
  known->doubt |= known->names[edge.name].silent;
  if (i)
   *states += known->names[edge.name].mark;
  if (!edge.package && !edge.words && !known->names[edge.name].silent)
   headers_expand(known, ask, edge.name);
 }
 return any;
}

/** headers_empty - Free what @known holds; it knows nothing then. */
static void headers_empty(WpeHeadersKnown *known)
{
 int i;

 for (i = 0; i < known->by_name.n; i++)
 {
  free(known->names[i].edges.list);
  free(known->names[i].wants.list);
 }
 for (i = 0; i < known->texts_n; i++)
  free(known->texts[i]);
 free(known->texts);
 free(known->names);
 free(known->objects);
 free(known->folders);
 free(known->defines);
 free(known->wants);
 free(known->queue.list);
 free(known->said.list);
 headers_index_end(&known->by_name);
 headers_index_end(&known->by_object);
 headers_index_end(&known->by_folder);
 headers_index_end(&known->by_macro);
 headers_index_end(&known->by_want);
 memset(known, 0, sizeof *known);
}

/** headers_words - The number that stands for the compile's words. */
static unsigned long long headers_words(const WpeHeadersAsk *ask)
{
 unsigned long long words = WPE_HASH_START;
 int i;

 for (i = 0; i < ask->nwords; i++)
  if (ask->words[i])
   words = wpe_progname_hash(words, ask->words[i]);
 return words;
}

/**
 * headers_known_for - What is known for the compile that asks, if need be nothing.
 * @known: where it is kept.  Return: NULL without memory.
 */
static WpeHeadersKnown *headers_known_for(WpeHeadersKnown **known, const WpeHeadersAsk *ask)
{
 unsigned long long words = headers_words(ask);

 if (*known && (*known)->words == words)
  return *known;
 if (*known)
  headers_empty(*known);
 else if ((*known = calloc(1, sizeof **known)) == NULL)
  return NULL;
 (*known)->words = words;
 (*known)->round = 1;
 return headers_name(*known, "") == HEADERS_COMMAND ? *known : NULL;
}

/** wpe_headers_forget - See we_headers.h. */
void wpe_headers_forget(WpeHeadersKnown **known)
{
 if (*known)
  headers_empty(*known);
 free(*known);
 *known = NULL;
}

/** wpe_headers_look - See we_headers.h. */
int wpe_headers_look(const char *source, const WpeHeadersAsk *ask, unsigned long long *states)
{
 WpeHeadersKnown *own = NULL, **kept = ask->known ? ask->known : &own;
 WpeHeadersKnown *known = headers_known_for(kept, ask);
 unsigned long long before = *states;
 int again, doubt = 1;

 if (known)
 {
  do
  {
   *states = before;
   again = headers_look_once(known, ask, source, states);
  } while (again > 0);
  doubt = known->doubt;
 }
 if (!known || !ask->known)
  wpe_headers_forget(kept);
 return doubt;
}
