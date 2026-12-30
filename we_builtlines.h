#ifndef WE_BUILTLINES_H
#define WE_BUILTLINES_H

/* we_builtlines.h -- which line of the text a program was built from each
 * line of the edited text is.
 *
 * A debugger runs the built text and the editor shows the edited one.  For
 * each source the owner takes the text once, then follows every change of
 * its rows, so that a line number can be turned from one into the other. */

#include <time.h>

/* The two answers that are not a line.  Lines count from 1. */
#define WPE_BUILT_NONE      0      /* this line has none in the other text */
#define WPE_BUILT_NOT_KNOWN (-1)   /* the built text of the source is not known */

/* A source's text as it stands, read a row at a time.  A file's line is one
   row or more; @ends says whether row @y is the last of its line.  @text is
   the window's buffer: two windows on one file are told apart by it. */
typedef struct
{
 const void *text;
 int (*rows)(const void *text);
 int (*len)(const void *text, int y);
 int (*byte)(const void *text, int y, int i);
 int (*ends)(const void *text, int y);
} WpeBuiltText;

/** Forget every source: the next session takes its texts anew. */
void wpe_built_forget_all(void);
/** Is any source taken?  Lets a caller skip the work of naming a file. */
int wpe_built_any(void);
/** Is @path taken already (with its text, or as not known)? */
int wpe_built_has(const char *path);
/** Is the built text of @path known?  Reads no text. */
int wpe_built_known(const char *path);
/** Take @t as the text @path was built from.  The first taking wins. */
void wpe_built_add(const char *path, const WpeBuiltText *t);
/** The same for a source first seen during a session: a file written after
    @start is not the built text, and its lines are not known. */
void wpe_built_add_late(const char *path, const WpeBuiltText *t,
                        const struct timespec *file_time,
                        const struct timespec *start);
/** Rows @y .. @y+@n_del of @path became @n_ins rows; @t is the text after.
    Return: 1 when the lines followed; 0 for a text not seen before the
    change, or one not known. */
int wpe_built_moved(const char *path, const WpeBuiltText *t, int y, int n_del,
                    int n_ins);
/** The rows of @path changed without notices (its window was opened anew):
    its lines are found again by their text at the next question. */
void wpe_built_rows_lost(const char *path);
/** The window of @path closes: keep where each built line stands, so that
    wpe_built_to_now and wpe_now_to_built still answer with no text (NULL). */
void wpe_built_closed(const char *path, const WpeBuiltText *t);
/** The line the built line @line of @path is now. */
int wpe_built_to_now(const char *path, const WpeBuiltText *t, int line);
/** The built line that line @line of @path, as it stands now, is. */
int wpe_now_to_built(const char *path, const WpeBuiltText *t, int line);
/** For the unit test: the @n-th allocation from now fails; -1 for none. */
void wpe_built_test_fail_after(int n);

#endif
