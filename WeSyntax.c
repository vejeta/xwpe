/*-------------------------------------------------------------------------*\
  <WeSyntax.c> -- Xwpe routines for syntax highlighting support

  Date      Programmer  Description
  05/24/97  Dennis      Created based on functions from "we_progn.c".
\*-------------------------------------------------------------------------*/

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Original header of "we_progn.c"
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
/* we_progn.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Includes
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "Xwpe.h"
#include "WeExpArr.h"
#include "WeProg.h"
#include "WeString.h"
#include "we_places.h"
#include "we_fmt.h"
#include "we_read.h"
#include "we_synrow.h"

/** The longest character constant of C and C++ the editor colours: 'RIFF'. */
#define WPE_SYN_C_CHAR_SPAN 4

#define SYNTAX_FILE_WHAT "syntax file"  /* the noun of a refusal; the rules fall back to the built-in ones */

unsigned char *WpeCReservedWord[] = {
 "auto", "break", "case", "char", "const", "continue", "default", "do",
 "double", "else", "enum", "extern", "float", "for", "goto", "if", "int",
 "long", "register", "return", "short", "signed", "sizeof", "static",
 "struct", "switch", "typedef", "union", "unsigned", "void", "volatile",
 "while", NULL
};

#define WpeCLongOperator NULL

unsigned char *WpeCxxReservedWord[] = {
 "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case",
 "catch", "char", "class", "compl", "const", "const_cast", "continue",
 "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
 "explicit", "extern", "false", "float", "for", "friend", "goto", "if",
 "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not",
 "not_eq", "operator", "or", "or_eq", "private", "protected", "public",
 "register", "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static",
 "static_cast", "struct", "switch", "template", "this", "throw", "true",
 "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
 "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq", NULL
};

#define WpeCxxLongOperator NULL

WpeSyntaxRule WpeCSyntaxRule = {
 WpeCReservedWord, WpeCLongOperator, "~^()[]{}<>+-/*%=|&!.?:,;", "/*", "*/",
 "", '\"', '\'', '#', '\\', '\\', '\0', -1, 1000, -1, "",
 WPE_SYN_C_CHAR_SPAN, '\'', 1
};

WpeSyntaxRule WpeCxxSyntaxRule = {
 WpeCxxReservedWord, WpeCxxLongOperator, "~^()[]{}<>+-/*%=|&!.?:,;", "/*",
 "*/", "//", '\"', '\'', '#', '\\', '\\', '\0', -1, 1000, -1, "",
 WPE_SYN_C_CHAR_SPAN, '\'', 1
};

/*WpeSyntaxExt WpeCSyntaxExt   = { ".c", &WpeCSyntaxRule };
WpeSyntaxExt WpeCxxSyntaxExt = { ".C", &WpeCxxSyntaxRule };
WpeSyntaxExt WpeHSyntaxExt   = { ".h", &WpeCxxSyntaxRule };*/

/* Definition of all programming language syntax (Note: This is an expandable
  array and must be destroyed with WpeExpArrayDestroy()) */
WpeSyntaxExt **WpeSyntaxDef = NULL;


int WpeReservedWordCompare(const void *x, const void *y)
{
 return (strcmp(*((char **)x), *((char **)y)));
}

/**
 * WpeSyntaxGetPersonal - The user's own syntax file, "~/.xwpe/syntax_def".
 * @filename/@n: receive the path.
 *
 * The user's file is read in preference to the system's, so a home folder
 * the system cannot hold (a long temporary folder, say) gives no personal
 * file rather than the file of a cut folder.  With no home folder known
 * there is no personal file: never one in the root folder, and never one in
 * the folder the editor was started in, which may be a cloned project's.
 * Return: 0, or -1 with @filename empty when there is no home or the path
 * does not fit.
 */
static int WpeSyntaxGetPersonal(char *filename, size_t n)
{
#ifdef DJGPP
 return wpe_path_copy(filename, n, "./" SYNTAX_FILE);
#else
 char home[WPE_PATH_SIZE];

 if (wpe_user_home(home, sizeof home) != 0)
 {
  if (n)
   filename[0] = '\0';
  return -1;
 }
 if (wpe_path_join(filename, n, home, XWPE_HOME) ||
     wpe_path_cat(filename, n, "/" SYNTAX_FILE))
 {
  if (n)
   filename[0] = '\0';
  return -1;
 }
 return 0;
#endif
}

/**
 * WpeSyntaxGetSystem - The syntax file installed with the editor.
 * @filename/@n: receive the path.
 * Return: 0, or -1 with @filename empty when the path does not fit.
 */
static int WpeSyntaxGetSystem(char *filename, size_t n)
{
 return wpe_path_join(filename, n, e_lib_dir(), SYNTAX_FILE);
}

/**
 * WpeSyntaxOpenPersonal - Open the user's own syntax file, if there is one.
 * @buf/@n: scratch for its path.
 * Return: the open file, or NULL.
 */
static FILE *WpeSyntaxOpenPersonal(char *buf, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(SYNTAX_FILE_WHAT);
 WpeReadOutcome o;

 if (WpeSyntaxGetPersonal(buf, n))
  return NULL;
 return wpe_read_stream_open(buf, &ask, &o);
}

/**
 * WpeSyntaxOpenSystem - Open the syntax file installed with the editor.
 * @buf/@n: scratch for its path.
 * Return: the open file, or NULL.
 */
static FILE *WpeSyntaxOpenSystem(char *buf, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(SYNTAX_FILE_WHAT);
 WpeReadOutcome o;

 if (WpeSyntaxGetSystem(buf, n))
  return NULL;
 return wpe_read_stream_open(buf, &ask, &o);
}

/**
 * WpeSyntaxAddBuiltinRules - The C and C++ rules the editor carries, for a
 * machine with no syntax_def file at all, so a source file is still
 * highlighted.
 */
static void WpeSyntaxAddBuiltinRules(void)
{
 WpeSyntaxExt *new_syntax;

 /* C Syntax (".c" extension) */
 new_syntax = WpeMalloc(sizeof(WpeSyntaxExt));
 new_syntax->extension = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
 new_syntax->extension[0] = strdup(".c");
 new_syntax->syntax_rule = &WpeCSyntaxRule;
 new_syntax->options_said = WPE_SYNTAX_SAID_ALL;
 WpeExpArrayAdd((void **)&WpeSyntaxDef, &new_syntax);
 /* C++ Syntax (".C", ".cpp", ".cxx", ".cc", ".h", and ".hpp" extensions) */
 new_syntax = WpeMalloc(sizeof(WpeSyntaxExt));
 new_syntax->extension = (char **)WpeExpArrayCreate(6, sizeof(char *), 1);
 new_syntax->extension[0] = strdup(".C");
 new_syntax->extension[1] = strdup(".cpp");
 new_syntax->extension[2] = strdup(".cxx");
 new_syntax->extension[3] = strdup(".cc");
 new_syntax->extension[4] = strdup(".h");
 new_syntax->extension[5] = strdup(".hpp");
 new_syntax->syntax_rule = &WpeCxxSyntaxRule;
 new_syntax->options_said = WPE_SYNTAX_SAID_ALL;
 WpeExpArrayAdd((void **)&WpeSyntaxDef, &new_syntax);
 /*WpeSyntaxDef[2] = &WpeHSyntaxExt;*/
}

/** How many bytes one word of a syntax_def may take, with its terminator. */
#define WPE_SYNTAX_WORD_SIZE 4096

/** What the user reads when a word of the syntax_def does not fit; the
 *  first %s says which file ("personal" or "installed"), the second names it. */
#define WPE_SYNTAX_WORD_TOO_LONG_FMT "A word of the %s syntax_def is too long: "

/** Room for that sentence with the file's path in it. */
#define WPE_SYNTAX_MSG_SIZE 1024

/** Columns an error box keeps for its frame and the margin of the screen. */
#define WPE_SYNTAX_BOX_MARGIN 12

/** The least of the path that is worth showing when the screen is narrow. */
#define WPE_SYNTAX_PATH_MIN_SHOWN 8

/** The file being read: the open file, which of the two it is, and its path. */
typedef struct
{
 FILE *file;
 const char *which;
 const char *path;
} WpeSyntaxSource;

/** The answers of WpeSyntaxReadWord. */
#define WPE_SYNTAX_WORD_OK 1
#define WPE_SYNTAX_WORD_END 0
#define WPE_SYNTAX_WORD_LONG (-1)

/**
 * WpeSyntaxReadWord - Read the next blank separated word of a syntax_def.
 * @syntax_file: the open file; @word/@n: the buffer and its size.
 *
 * A word longer than the buffer is read to its end and refused, never cut
 * and never written past the buffer, so a damaged or hostile personal
 * syntax_def cannot end the editor when it starts.
 * Return: WPE_SYNTAX_WORD_OK with the word in @word, WPE_SYNTAX_WORD_END at
 * the end of the file, WPE_SYNTAX_WORD_LONG with @word empty.
 */
static int WpeSyntaxReadWord(FILE *syntax_file, char *word, size_t n)
{
 size_t len = 0;
 int c, too_long = 0;

 word[0] = '\0';
 do
  c = getc(syntax_file);
 while (c != EOF && isspace(c));
 if (c == EOF)
  return WPE_SYNTAX_WORD_END;
 while (c != EOF && !isspace(c))
 {
  if (len + 1 < n)
   word[len++] = (char)c;
  else
   too_long = 1;
  c = getc(syntax_file);
 }
 if (c != EOF)
  ungetc(c, syntax_file);
 word[len] = '\0';
 if (too_long)
 {
  word[0] = '\0';
  return WPE_SYNTAX_WORD_LONG;
 }
 return WPE_SYNTAX_WORD_OK;
}

/**
 * WpeSyntaxSayWordTooLong - Tell the user which syntax_def has a word the
 * editor cannot hold.
 * @cn: part of the old code e_error needs; @src: the file being read.
 *
 * A user with a personal file and the installed one needs to know which to
 * edit: the box names the kind and the path, shortened at its front so the
 * box stays within the screen.
 */
static void WpeSyntaxSayWordTooLong(ECNT *cn, const WpeSyntaxSource *src)
{
 char head[WPE_SYNTAX_MSG_SIZE];
 char msg[WPE_SYNTAX_MSG_SIZE];
 char shown[WPE_SYNTAX_MSG_SIZE];
 int room;

 snprintf(head, sizeof head, WPE_SYNTAX_WORD_TOO_LONG_FMT, src->which);
 room = MAXSCOL - WPE_SYNTAX_BOX_MARGIN - (int)strlen(head);
 if (room < WPE_SYNTAX_PATH_MIN_SHOWN)
  room = WPE_SYNTAX_PATH_MIN_SHOWN;
 /* The path loses its front, never the file's own name, and the cut is
    marked with "..." where a character starts. */
 wpe_fmt_shown_tail(shown, (size_t)room + 1, src->path);
 snprintf(msg, sizeof msg, "%s%s", head, shown);
 e_error(msg, 0, cn->fb);
}

/**
 * WpeSyntaxNeedWord - Read a word the entry in the file cannot do without.
 * @cn: part of the old code e_error needs; @src: the file being read;
 * @word, @n: as WpeSyntaxReadWord.
 *
 * Says in a box why the entry is given up: the file ends early, or a word
 * is longer than the editor holds.
 * Return: 1 with the word, 0 after the box.
 */
static int WpeSyntaxNeedWord(ECNT *cn, const WpeSyntaxSource *src, char *word, size_t n)
{
 int state = WpeSyntaxReadWord(src->file, word, n);

 if (state == WPE_SYNTAX_WORD_OK)
  return 1;
 if (state == WPE_SYNTAX_WORD_LONG)
  WpeSyntaxSayWordTooLong(cn, src);
 else
  e_error("Error reading syntax_def", 0, cn->fb);
 return 0;
}

/** The most words one list of a syntax_def entry (extensions, reserved
 *  words, long operators) may hold.  The shipped file stays far below it. */
#define WPE_SYNTAX_MAX_COUNT 100000

/**
 * WpeSyntaxCountInRange - Whether a number read from a syntax_def can be
 * the length of a list.
 * @n: the number as the file wrote it.
 *
 * A personal syntax_def is a file the user edits by hand.  A negative or an
 * absurdly large count in it must not decide how much memory the editor
 * takes; such an entry is given up and the editor starts as usual.
 * Return: 1 when 0 <= @n <= WPE_SYNTAX_MAX_COUNT, else 0.
 */
static int WpeSyntaxCountInRange(long n)
{
 return n >= 0 && n <= WPE_SYNTAX_MAX_COUNT;
}

/**
 * WpeSyntaxReadCount - Read the number that says how many words follow in
 * an entry.
 * @cn: part of the old code e_error needs; @src: the file being read;
 * @count: where the number goes.
 *
 * Says in a box why the entry is given up: the number is missing, negative
 * or larger than WPE_SYNTAX_MAX_COUNT.  Nothing is allocated from a number
 * that was refused.
 * Return: 1 with the count, 0 after the box.
 */
static int WpeSyntaxReadCount(ECNT *cn, const WpeSyntaxSource *src, int *count)
{
 long n;

 if (fscanf(src->file, "%ld", &n) != 1 || !WpeSyntaxCountInRange(n))
 {
  e_error("Error reading syntax_def", 0, cn->fb);
  return 0;
 }
 *count = (int)n;
 return 1;
}

/**
 * WpeSyntaxReadColumn - Read one of the three column numbers of an entry.
 * @src: the file being read; @column: where the number goes.
 *
 * A column is compared with the place of a byte in a row, so any number an
 * int holds is safe; one beyond it would be turned by the conversion into a
 * number the user never wrote (4294967295 into -1, which makes every byte a
 * comment).  Such an entry is given up instead.
 * Return: 1 with the column, 0 when it is missing or beyond an int.
 */
static int WpeSyntaxReadColumn(const WpeSyntaxSource *src, int *column)
{
 long long n;   /* wider than an int on every platform, i386 included */

 if (fscanf(src->file, "%lld", &n) != 1 || n < INT_MIN || n > INT_MAX)
  return 0;
 *column = (int)n;
 return 1;
}

/**
 * WpeSyntaxReadColumns - Read the special, continue and comment columns of
 * an entry.
 * @cn: part of the old code e_error needs; @src: the file being read;
 * @rule: receives the three columns.
 *
 * Says in a box why the entry is given up when one of them is missing or
 * beyond an int.
 * Return: 1 with the columns, 0 after the box.
 */
static int WpeSyntaxReadColumns(ECNT *cn, const WpeSyntaxSource *src, WpeSyntaxRule *rule)
{
 if (WpeSyntaxReadColumn(src, &rule->special_column) &&
     WpeSyntaxReadColumn(src, &rule->continue_column) &&
     WpeSyntaxReadColumn(src, &rule->comment_column))
  return 1;
 e_error("Error reading syntax_def", 0, cn->fb);
 return 0;
}

/**
 * WpeSyntaxExtCount - Read the first word of an entry as the number of
 * extensions it lists.
 * @word: the first word; @count: set to the number, or 0 when the word is
 * itself the only extension.
 * Return: 0 when the word is a number above WPE_SYNTAX_MAX_COUNT, else 1.
 */
static int WpeSyntaxExtCount(const char *word, int *count)
{
 char *end;
 long n = strtol(word, &end, 10);

 *count = 0;
 if (end == word || n <= 0)
  return 1;
 if (!WpeSyntaxCountInRange(n))
  return 0;
 *count = (int)n;
 return 1;
}

/** The words that may follow the three column numbers of an entry. */
#define WPE_SYNTAX_OPT_SPAN "char-span"
#define WPE_SYNTAX_OPT_SEPARATOR "number-separator"
#define WPE_SYNTAX_OPT_SPLICE "line-splice"

/** Room for the sentence of a refused option word: it is cut to this. */
#define WPE_SYNTAX_OPT_BOX_SIZE 80

/**
 * WpeSyntaxIsOptionWord - Whether a word after an entry's column numbers is
 * an option of that entry (name=value) and not the first word of the next.
 * @word: the word.
 *
 * An entry starts with a count or an extension (which begins with a dot), so
 * a word that starts with a letter and holds an equals sign cannot be one.
 */
static int WpeSyntaxIsOptionWord(const char *word)
{
 return isalpha((unsigned char)word[0]) && strchr(word, '=') != NULL;
}

/**
 * WpeSyntaxSayBadOption - Tell the user which option word of the syntax_def
 * the editor ignores.
 * @cn: part of the old code e_error needs; @src: the file being read;
 * @word: the refused word.
 *
 * The entry and the rest of the file still load, so one misspelt word does
 * not cost a user the languages after it.
 */
static void WpeSyntaxSayBadOption(ECNT *cn, const WpeSyntaxSource *src,
                                  const char *word)
{
 char msg[WPE_SYNTAX_OPT_BOX_SIZE];

 /* A long word is cut and marked by the format owner, so the box stays
    within the screen. */
 WPE_FMT_SHOWN(msg, "Option ignored in the %s syntax_def: %s", src->which,
                word);
 e_error(msg, 0, cn->fb);
}

/**
 * WpeSyntaxApplyOption - Set one option of an entry from its word.
 * @ext: the entry; @word: "char-span=N" or "number-separator=C".
 * Return: 1 when it was a good option and is set, 0 when the name is not
 * known or the value is out of range (nothing is changed).
 */
static int WpeSyntaxApplyOption(WpeSyntaxExt *ext, const char *word)
{
 const char *eq = strchr(word, '=');
 size_t name_len = (size_t)(eq - word);
 const char *value = eq + 1;
 char *end;
 long span;

 if (name_len == strlen(WPE_SYNTAX_OPT_SPAN) &&
     !strncmp(word, WPE_SYNTAX_OPT_SPAN, name_len))
 {
  span = strtol(value, &end, 10);
  if (end == value || *end != '\0' || span < 0 || span > WPE_SYN_ESCAPE_SPAN)
   return 0;
  ext->syntax_rule->char_constant_span = (int)span;
  ext->options_said |= WPE_SYNTAX_SAID_SPAN;
  return 1;
 }
 if (name_len == strlen(WPE_SYNTAX_OPT_SEPARATOR) &&
     !strncmp(word, WPE_SYNTAX_OPT_SEPARATOR, name_len))
 {
  if (strlen(value) != 1)
   return 0;
  ext->syntax_rule->number_separator = (unsigned char)value[0];
  ext->options_said |= WPE_SYNTAX_SAID_SEPARATOR;
  return 1;
 }
 if (name_len == strlen(WPE_SYNTAX_OPT_SPLICE) &&
     !strncmp(word, WPE_SYNTAX_OPT_SPLICE, name_len))
 {
  if (strcmp(value, "0") && strcmp(value, "1"))
   return 0;
  ext->syntax_rule->line_splice = (unsigned char)(value[0] == '1');
  ext->options_said |= WPE_SYNTAX_SAID_SPLICE;
  return 1;
 }
 return 0;
}

/**
 * WpeSyntaxReadOptions - Read the option words that follow an entry's three
 * column numbers.
 * @cn/@src: as WpeSyntaxParseFile; @ext: the entry; @held/@has_held: where a
 * word that is not an option is kept for the next entry.
 *
 * A user whose entry has no option words keeps today's reading of it (the
 * installed entry of the language fills the words that are missing, see
 * WpeSyntaxFillFromInstalled).
 * Return: WPE_SYNTAX_WORD_OK, WPE_SYNTAX_WORD_END at the end of the file, or
 * WPE_SYNTAX_WORD_LONG after saying a word is too long.
 */
static int WpeSyntaxReadOptions(ECNT *cn, const WpeSyntaxSource *src,
                                WpeSyntaxExt *ext, char *held, size_t n,
                                int *has_held)
{
 int state;

 while ((state = WpeSyntaxReadWord(src->file, held, n)) ==
        WPE_SYNTAX_WORD_OK)
 {
  if (!WpeSyntaxIsOptionWord(held))
  {
   *has_held = 1;
   return WPE_SYNTAX_WORD_OK;
  }
  if (!WpeSyntaxApplyOption(ext, held))
   WpeSyntaxSayBadOption(cn, src, held);
 }
 if (state == WPE_SYNTAX_WORD_LONG)
  WpeSyntaxSayWordTooLong(cn, src);
 return state;
}

/**
 * WpeSyntaxParseFile - Read every language of an open syntax_def into
 * @defs.
 * @cn: part of the old code e_error needs; @src: the open file with its
 * kind and path; @defs: the expandable array the entries are added to.
 *
 * Stops at the first entry that is cut short and says so; the languages
 * read before it stay.  Does not close
 * the file: whoever opened it does, once, so no return path can leave the
 * editor holding the file for as long as it runs (and handing it to every
 * program it starts).
 */
static void WpeSyntaxParseFile(ECNT *cn, const WpeSyntaxSource *src,
                               WpeSyntaxExt ***defs)
{
 FILE *syntax_file = src->file;
 WpeSyntaxExt *new_syntax;
 char tmp[WPE_SYNTAX_WORD_SIZE];
 char held[WPE_SYNTAX_WORD_SIZE];
 int has_held = 0;
 int reserved_num, long_op_num;
 int i, k, state = WPE_SYNTAX_WORD_OK;

 while (has_held ||
        (state = WpeSyntaxReadWord(syntax_file, tmp, sizeof tmp)) ==
        WPE_SYNTAX_WORD_OK)
 {
  if (has_held)
  {
   memcpy(tmp, held, sizeof tmp);
   has_held = 0;
  }
  new_syntax = WpeMalloc(sizeof(WpeSyntaxExt));
  new_syntax->options_said = 0;
  if (!WpeSyntaxExtCount(tmp, &i))
  {
   e_error("Error reading syntax_def", 0, cn->fb);
   return ;
  }
  if (i > 0)
  {
   new_syntax->extension = (char **)WpeExpArrayCreate(i, sizeof(char *), 1);
   for (k = 0; k < i; k++)
   {
    if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
     return ;
    new_syntax->extension[k] = WpeStrdup(tmp);
   }
  }
  else
  {
   new_syntax->extension = (char **)WpeExpArrayCreate(1, sizeof(char *), 1);
   new_syntax->extension[0] = WpeStrdup(tmp);
  }
  new_syntax->syntax_rule = WpeMalloc(sizeof(WpeSyntaxRule));
  new_syntax->syntax_rule->char_constant_span = 0;
  new_syntax->syntax_rule->number_separator = 0;
  new_syntax->syntax_rule->line_splice = 0;
  if (!WpeSyntaxReadCount(cn, src, &reserved_num))
   return ;
  new_syntax->syntax_rule->reserved_word = WpeMalloc((reserved_num + 1) *
                                                     sizeof(char *));
  for (i = 0; i < reserved_num; i++)
  {
   if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
    return ;
   new_syntax->syntax_rule->reserved_word[i] = WpeStrdup(tmp);
  }
  new_syntax->syntax_rule->reserved_word[i] = NULL;
  if (!WpeSyntaxReadCount(cn, src, &long_op_num))
   return ;
  new_syntax->syntax_rule->long_operator = WpeMalloc((long_op_num + 1) *
                                                     sizeof(char *));
  for (i = 0; i < long_op_num; i++)
  {
   if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
    return ;
   new_syntax->syntax_rule->long_operator[i] = WpeStrdup(tmp);
  }
  new_syntax->syntax_rule->long_operator[i] = NULL;
  if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
   return ;
  new_syntax->syntax_rule->single_operator = WpeStrdup(strcmp(tmp, "NULL") ? tmp : "");
  if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
   return ;
  new_syntax->syntax_rule->begin_comment = WpeStrdup(strcmp(tmp, "NULL") ? tmp : "");
  if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
   return ;
  new_syntax->syntax_rule->end_comment = WpeStrdup(strcmp(tmp, "NULL") ? tmp : "");
  if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
   return ;
  new_syntax->syntax_rule->line_comment = WpeStrdup(strcmp(tmp, "NULL") ? tmp : "");
  if (!WpeSyntaxNeedWord(cn, src, tmp, sizeof tmp))
   return ;
  new_syntax->syntax_rule->special_comment = WpeStrdup(strcmp(tmp, "NULL") ? tmp : "");
  if (fscanf(syntax_file, " %c%c%c%c%c%c",
             &new_syntax->syntax_rule->string_constant,
             &new_syntax->syntax_rule->char_constant,
             &new_syntax->syntax_rule->preproc_cmd,
             &new_syntax->syntax_rule->quoting_char,
             &new_syntax->syntax_rule->continue_char,
             &new_syntax->syntax_rule->insensitive) != 6)
  {
   e_error("Error reading syntax_def", 0, cn->fb);
   return ;
  }
  /* This is currently a mess but this format of syntax_def is unlikely to
    stay - Dennis */
  if (new_syntax->syntax_rule->string_constant == ' ')
  {
   new_syntax->syntax_rule->string_constant = '\0';
  }
  if (new_syntax->syntax_rule->char_constant == ' ')
  {
   new_syntax->syntax_rule->char_constant = '\0';
  }
  if (new_syntax->syntax_rule->preproc_cmd == ' ')
  {
   new_syntax->syntax_rule->preproc_cmd = '\0';
  }
  if (new_syntax->syntax_rule->quoting_char == ' ')
  {
   new_syntax->syntax_rule->quoting_char = '\0';
  }
  if (new_syntax->syntax_rule->continue_char == ' ')
  {
   new_syntax->syntax_rule->continue_char = '\0';
  }
  if (new_syntax->syntax_rule->insensitive == ' ')
  {
   new_syntax->syntax_rule->insensitive = '\0';
  }
  else
  {
   /* Convert all reserved words to upper case for case insensitive syntax */
   for (i = 0; new_syntax->syntax_rule->reserved_word[i]; i++)
   {
    WpeStringToUpper(new_syntax->syntax_rule->reserved_word[i]);
   }
   /* Convert all long operators to upper case for case insensitive syntax */
   for (i = 0; new_syntax->syntax_rule->long_operator[i]; i++)
   {
    WpeStringToUpper(new_syntax->syntax_rule->long_operator[i]);
   }
  }
  if (!WpeSyntaxReadColumns(cn, src, new_syntax->syntax_rule))
   return ;
  qsort(new_syntax->syntax_rule->reserved_word, reserved_num, sizeof(char *),
        WpeReservedWordCompare);
  qsort(new_syntax->syntax_rule->long_operator, long_op_num, sizeof(char *),
        WpeReservedWordCompare);
  state = WpeSyntaxReadOptions(cn, src, new_syntax, held, sizeof held,
                               &has_held);
  WpeExpArrayAdd((void **)defs, &new_syntax);
  if (state == WPE_SYNTAX_WORD_LONG)
   return ;
 }
 if (state == WPE_SYNTAX_WORD_LONG)
  WpeSyntaxSayWordTooLong(cn, src);
}

/**
 * WpeSyntaxFreeEntries - Give back the entries of a syntax_def read only to
 * look words up in it.
 * @defs: the expandable array WpeSyntaxParseFile filled.
 */
static void WpeSyntaxFreeEntries(WpeSyntaxExt **defs)
{
 WpeSyntaxRule *rule;
 int i, k;

 for (i = 0; i < WpeExpArrayGetSize(defs); i++)
 {
  for (k = 0; k < WpeExpArrayGetSize(defs[i]->extension); k++)
   free(defs[i]->extension[k]);
  WpeExpArrayDestroy(defs[i]->extension);
  rule = defs[i]->syntax_rule;
  for (k = 0; rule->reserved_word[k]; k++)
   free(rule->reserved_word[k]);
  free(rule->reserved_word);
  for (k = 0; rule->long_operator[k]; k++)
   free(rule->long_operator[k]);
  free(rule->long_operator);
  free(rule->single_operator);
  free(rule->begin_comment);
  free(rule->end_comment);
  free(rule->line_comment);
  free(rule->special_comment);
  free(rule);
  free(defs[i]);
 }
 WpeExpArrayDestroy(defs);
}

/**
 * WpeSyntaxFindInstalled - The installed entry for the same language as a
 * personal one.
 * @entry: a personal entry; @installed: the entries of the installed file.
 * Return: the entry that shares an extension with @entry, or NULL.
 */
static WpeSyntaxExt *WpeSyntaxFindInstalled(const WpeSyntaxExt *entry,
                                            WpeSyntaxExt **installed)
{
 int i, k, m;

 for (i = 0; i < WpeExpArrayGetSize(installed); i++)
  for (k = 0; k < WpeExpArrayGetSize(entry->extension); k++)
   for (m = 0; m < WpeExpArrayGetSize(installed[i]->extension); m++)
    if (!strcmp(entry->extension[k], installed[i]->extension[m]))
     return installed[i];
 return NULL;
}

/**
 * WpeSyntaxAnyOptionMissing - Whether some entry of a personal file leaves
 * out an option word.
 * @defs: the entries just read.
 */
static int WpeSyntaxAnyOptionMissing(WpeSyntaxExt **defs)
{
 int i;

 for (i = 0; i < WpeExpArrayGetSize(defs); i++)
  if ((defs[i]->options_said & WPE_SYNTAX_SAID_ALL) != WPE_SYNTAX_SAID_ALL)
   return 1;
 return 0;
}

/**
 * WpeSyntaxFillFromInstalled - Give a personal syntax_def the option words
 * its entries leave out, from the installed entry of the same language.
 * @cn: part of the old code e_error needs.
 *
 * A personal ~/.xwpe/syntax_def written for an older release has no option
 * words.  Read as 0 they would make its C entry take an apostrophe for the
 * start of a character constant that never ends, so a comment opened after
 * 1'000; would lose its colour on the rows below.  The user keeps what the file says (char-span=0
 * stays 0) and gets the installed value for every word it does not say.  A
 * language the installed file does not know keeps 0.
 */
static void WpeSyntaxFillFromInstalled(ECNT *cn)
{
 WpeSyntaxSource src;
 WpeSyntaxExt **installed;
 WpeSyntaxExt *same;
 char path[WPE_PATH_SIZE];
 int i;

 if (!WpeSyntaxAnyOptionMissing(WpeSyntaxDef))
  return ;
 src.which = "installed";
 src.file = WpeSyntaxOpenSystem(path, sizeof path);
 if (src.file == NULL)
  return ;
 src.path = path;
 installed = (WpeSyntaxExt **)WpeExpArrayCreate(0, sizeof(WpeSyntaxExt *), 4);
 WpeSyntaxParseFile(cn, &src, &installed);
 fclose(src.file);
 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++)
 {
  same = WpeSyntaxFindInstalled(WpeSyntaxDef[i], installed);
  if (same == NULL)
   continue;
  if (!(WpeSyntaxDef[i]->options_said & WPE_SYNTAX_SAID_SPAN))
   WpeSyntaxDef[i]->syntax_rule->char_constant_span =
    same->syntax_rule->char_constant_span;
  if (!(WpeSyntaxDef[i]->options_said & WPE_SYNTAX_SAID_SEPARATOR))
   WpeSyntaxDef[i]->syntax_rule->number_separator =
    same->syntax_rule->number_separator;
  if (!(WpeSyntaxDef[i]->options_said & WPE_SYNTAX_SAID_SPLICE))
   WpeSyntaxDef[i]->syntax_rule->line_splice =
    same->syntax_rule->line_splice;
 }
 WpeSyntaxFreeEntries(installed);
}

/**
 * WpeSyntaxReadFile - Read the programming language syntax file at start-up:
 * the user's own, else the one installed, else the built-in C and C++ rules.
 * @cn: part of the old code e_error needs.
 *
 * The file is closed here, once, however the parser ends, so the editor does
 * not keep it open while it runs.
 */
void WpeSyntaxReadFile(ECNT *cn)
{
 WpeSyntaxSource src;
 char tmp[WPE_PATH_SIZE];

 WpeSyntaxDef = (WpeSyntaxExt **)WpeExpArrayCreate(0, sizeof(WpeSyntaxExt *), 4);
 src.which = "personal";
 src.file = WpeSyntaxOpenPersonal(tmp, sizeof tmp);
 if (src.file == NULL)
 {
  src.which = "installed";
  src.file = WpeSyntaxOpenSystem(tmp, sizeof tmp);
 }
 if (src.file == NULL)
 {
  WpeSyntaxAddBuiltinRules();
  return ;
 }
 src.path = tmp;
 WpeSyntaxParseFile(cn, &src, &WpeSyntaxDef);
 fclose(src.file);
 if (!strcmp(src.which, "personal"))
  WpeSyntaxFillFromInstalled(cn);
}

