#ifndef __WEPROG_H
#define __WEPROG_H
/*-------------------------------------------------------------------------*\
  <WeProg.h> -- Header file of Xwpe routines for programming support

  Date      Programmer  Description
  05/24/97  Dennis      Created for xwpe reorganization.
\*-------------------------------------------------------------------------*/

#ifdef __cplusplus
extern "C" {
#endif

/* needed for the time being to call old routines and data types */
#include "model.h"
#include "edit.h"

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  New Types
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
typedef struct wpeSyntaxRule {
 unsigned char **reserved_word;  /* Reserved words */
 unsigned char **long_operator;  /* Operators longer than a single character*/
 unsigned char *single_operator; /* Single character operators */
 unsigned char *begin_comment;   /* Comments begin with this string */
 unsigned char *end_comment;     /* Comments end with this string */
 unsigned char *line_comment;    /* Comments 'til end of line with this */
 unsigned char string_constant;  /* Character denoting string constant */
 unsigned char char_constant;    /* Character denoting character constant */
 unsigned char preproc_cmd;      /* Character denoting preprocessor commnand*/
 unsigned char quoting_char;     /* Quote the next character */
 unsigned char continue_char;    /* Line continues if this is last character*/
 unsigned char insensitive;      /* Set when language is not case sensitive */
 int continue_column;            /* Continues previous line if anything in
                                    the column (works?) */
 int comment_column;             /* Comments from this column on */

 /* If any character from the special comment string is found in the special
   column the rest of the line is a comment */
 int special_column;
 unsigned char *special_comment;

 /* How long a character constant may be.  A language whose apostrophe also
   marks something else (a Rust lifetime, a Scala symbol, a C++ digit
   separator) says here how many characters a real constant holds: the
   apostrophe opens a constant only when the closing one follows within that
   many characters, or after one escape.  0 means unbounded: the apostrophe
   always opens a constant (the reading of the 1993 editor). */
 int char_constant_span;

 /* Inside a number, this character followed by a letter or digit belongs to
   the number (C++14 writes 1'000'000).  0 means none. */
 unsigned char number_separator;

 /* Non-zero when a backslash at the end of a comment to the end of the row
   joins the next row to it (C and C++ do: translation phase 2 splices rows
   before comments are read).  0 means a row's comment ends with the row. */
 unsigned char line_splice;
} WpeSyntaxRule;

/* Which option words of a syntax_def entry its file said (the entry's own
   words win over the installed entry of the same language). */
#define WPE_SYNTAX_SAID_SPAN 1
#define WPE_SYNTAX_SAID_SEPARATOR 2
#define WPE_SYNTAX_SAID_SPLICE 4
#define WPE_SYNTAX_SAID_ALL (WPE_SYNTAX_SAID_SPAN | WPE_SYNTAX_SAID_SEPARATOR | \
                             WPE_SYNTAX_SAID_SPLICE)

typedef struct wpeSyntaxExt {
 char **extension;
 WpeSyntaxRule *syntax_rule;
 unsigned char options_said;   /* WPE_SYNTAX_SAID_* bits, read by the loader */
} WpeSyntaxExt;

/* Necessary for the time being */
extern WpeSyntaxExt **WpeSyntaxDef;


void WpeSyntaxReadFile(ECNT *cn);


#ifdef __cplusplus
}
#endif

#endif

