/* we_ai_lines.h -- a line of words: how the assistant's run is written down while it is open.

   What an editor that ends in the middle of the assistant's work must leave behind is text, one line for one
   thing: a letter and words with one blank between them.  A word never holds a blank, a line break or a lone
   backslash; those are escaped, and a word with nothing in it is written as an escape too, so a name may hold
   any byte.  The checkpoint's record (we_ai_ckrec.c) and the file of an open run (we_ai_openrun.c) both write
   and read such lines through here.

   The reader treats a line as foreign text: everything it hands out was checked, and one thing that is not
   what it should be makes the whole line bad.

   Plain C with the format and the look owners, so a unit test links it alone. */
#ifndef WE_AI_LINES_H
#define WE_AI_LINES_H

#include "we_fmt.h"
#include "we_seen.h"

/** The most words a line has. */
#define WPE_LINE_WORDS 24
/** The hex digits of a digest, and the NUL. */
#define WPE_LINE_HEX   65

/** Add a blank and a word, escaped. */
void wpe_line_add_word(WpeFmtText *t, const char *word);
/** Add a blank and a number. */
void wpe_line_add_number(WpeFmtText *t, long long v);
/** Add a blank and a look, all its fields as one word. */
void wpe_line_add_look(WpeFmtText *t, const WpeSeen *s);

/** The words of a line being read. */
typedef struct {
 char       *own;                    /* the line's copy the words are in */
 char       *word[WPE_LINE_WORDS];
 int         n, at;
 int         bad;                    /* something was not what it should be */
 const char *root;                   /* the workspace: every name is it or below it ... */
 const char *as;                     /* ... or below this other name of it (it was opened through a link), or NULL */
} WpeLine;

/**
 * wpe_line_begin - Cut a line (without its line break) into its words.
 * @l: receives them; end it with wpe_line_end, whatever this returns.
 * @root/@as: the workspace, and the other name it was opened by, or NULL.
 * Return: 0, or -1 when a word is empty or wrongly escaped, there are too many, or memory ran out.
 */
int wpe_line_begin(WpeLine *l, const char *root, const char *as, const char *line);
/** The next word; "" with @bad set when the line has no more. */
const char *wpe_line_word(WpeLine *l);
/** The next word as a whole decimal number between @least and @most; 0 with @bad set when it is none. */
long long wpe_line_number(WpeLine *l, long long least, long long most);
/** The next word as the name of the workspace or of something below it, with no ".." in it. */
const char *wpe_line_path(WpeLine *l);
/** The next word as a look. */
void wpe_line_look(WpeLine *l, WpeSeen *s);
/** The next word as a digest, "" for a word with nothing in it. */
void wpe_line_digest(WpeLine *l, char out[WPE_LINE_HEX]);
/** Was the line whole: every word right, and none left? */
int wpe_line_whole(const WpeLine *l);
/** Give the line's memory back. */
void wpe_line_end(WpeLine *l);

/** Is this the workspace @root or a name below it, spelled plainly and with no ".." in it? */
int wpe_line_path_below(const char *path, const char *root);

#endif /* WE_AI_LINES_H */
