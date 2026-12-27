/* we_ai_ways.h -- the folders a revert opened for itself, and the bits each one is owed.

   A revert works in folders that may be closed to it: read-only ones of the user, and ones the run closed.  Each
   folder on the way to a file is opened once, in the order of the path, and stays open until the revert is over.
   Then every one gets the bits it is owed, the inner ones first, whatever failed in between.

   A line is in the checkpoint's folder before a folder is opened, so an editor that is killed in a revert leaves
   the next one what it owes.  The last line about a folder counts.

   Plain C with the lines and the format owner, so a unit test links it with nothing of the editor.  Nothing here
   looks at a folder or changes one. */
#ifndef WE_AI_WAYS_H
#define WE_AI_WAYS_H

#include <sys/types.h>

typedef struct {
 char  *path;
 mode_t gave;            /* the bits the revert gave it, while it works there */
 mode_t owed;            /* the bits it gets at the end: those it was found with, or those it had before the run */
 int    untouched;       /* not in the lines: nobody but the run had touched it when the revert opened it */
} WpeWay;

typedef struct {
 WpeWay *way;            /* by name, so a folder stands before those in it */
 int     n, cap;
} WpeWays;

/** wpe_ways_find - The entry of a folder, or NULL when the revert has not touched it. */
WpeWay *wpe_ways_find(const WpeWays *w, const char *path);

/** wpe_ways_set - Note a folder, or what it is owed now.  Return: 0, or -1 out of memory. */
int wpe_ways_set(WpeWays *w, const char *path, mode_t gave, mode_t owed);

/** wpe_ways_drop - Forget one folder: it could not be opened, or it has what it is owed. */
void wpe_ways_drop(WpeWays *w, const char *path);

/** wpe_ways_line - The line about one folder, malloc'd, NULL out of memory. */
char *wpe_ways_line(const WpeWay *way);

/**
 * wpe_ways_read - The folders from the lines an editor left.
 * @w: receives them; free it with wpe_ways_free.  @root/@as: the workspace, and the other name it was opened by, or NULL.
 * Return: how many lines could not be read (a last line that was cut among them): the others count.
 */
int wpe_ways_read(WpeWays *w, const char *text, const char *root, const char *as);

void wpe_ways_free(WpeWays *w);

#endif /* WE_AI_WAYS_H */
