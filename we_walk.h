/* we_walk.h -- the names of the files under a folder, collected outside the editor.
 *
 * What the user gets: a list of the project's files that opens at once, takes
 * keys while it fills, and never holds the editor, however slow or dead a disk
 * below the folder is.  Child processes read the folders, one for each mount;
 * what they find comes through pipes that the editor reads on its own loop.
 */
#ifndef WE_WALK_H
#define WE_WALK_H

#include <stddef.h>

/** What a walk may collect. */
typedef struct {
 size_t files;                 /* so many names, then the list is cut */
 size_t folders;               /* so many folders of one mount */
 int depth;                    /* so many folders deep */
} WpeWalkBounds;

typedef struct WpeWalk WpeWalk;

/** wpe_walk_start - Send a child through the working folder and all below it.
 *
 * Hidden names and node_modules are passed over; a link to a file is a file, a
 * link to a folder is not entered.  Return: the walk, NULL with no memory. */
WpeWalk *wpe_walk_start(const WpeWalkBounds *bounds);

/** wpe_walk_settle - Wait at most @ms for the end of the walk, reading no key.
 *
 * An ordinary project is through well inside a tenth of a second, so its list is
 * whole in the first picture.  Return: 1 when the walk is over. */
int wpe_walk_settle(WpeWalk *w, int ms);

/** wpe_walk_serve - Let the editor's loop go on with the walk.
 * @changed: called at its end and at most ten times a second before it, when
 * names came or what wpe_walk_silent says is another. */
void wpe_walk_serve(WpeWalk *w, void (*changed)(void *data), void *data);

/** wpe_walk_stop - End the walk's children and call nobody any more; the names stay. */
void wpe_walk_stop(WpeWalk *w);

/** wpe_walk_free - wpe_walk_stop, and give the names back too.  NULL is nothing. */
void wpe_walk_free(WpeWalk *w);

/** wpe_walk_names - The paths found so far, the shallow ones first, then by name.
 *
 * The array stays where it is for the whole walk and each path in it too; only
 * the order changes as more come. */
char *const *wpe_walk_names(WpeWalk *w, size_t *n);

int wpe_walk_over(const WpeWalk *w);         /* nothing more will come */
int wpe_walk_cut(const WpeWalk *w);          /* there are more than the bounds let in */
int wpe_walk_silent(const WpeWalk *w);       /* a folder is waited for that said nothing for a while */
int wpe_walk_left_out(const WpeWalk *w);     /* a folder that did not answer before is not asked again */
int wpe_walk_unread(const WpeWalk *w);       /* a folder was not read: no process, no descriptor, a child killed */

#endif /* WE_WALK_H */
