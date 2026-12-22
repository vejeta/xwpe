/* we_treedrop.h -- the one walk that removes a folder of the editor's own and
   everything below it.

   A room of the sandbox and the editor's run folder both hold folders a
   command made read-only or with no permission at all (a module cache is
   0555, the kernel's overlay work folder is 000).  A plain recursive remove
   stops at the first of them and leaves the copy on the disk.  This walk
   gives the user's bits to a folder of the user's own before it reads it,
   never follows a link, never crosses a device, and stops at a bound.

   Plain C with the path owner only, so a unit test links it with we_path.c. */
#ifndef WE_TREEDROP_H
#define WE_TREEDROP_H

#include <stddef.h>
#include <sys/types.h>

#define WPE_TREE_DROPPED    0          /* the folder is gone */
#define WPE_TREE_NOT_THERE  1          /* nothing at the name is the folder that was made: nothing was touched */
#define WPE_TREE_DROP_MAX   200000     /* the most entries a drop removes; past it the folder stays */
#define WPE_TREE_DROP_DEPTH 256        /* the deepest folder a drop walks into */

/**
 * wpe_tree_drop - Remove a folder from its path, if it is still the folder that was made.
 * @path: the folder; @dev, @ino: its identity as it was made; @mode: the permission bits it was made with.
 * @bound: the most entries to remove (WPE_TREE_DROP_MAX when 0 or less).
 * @lost: receives the name that stopped the removal (empty when none).
 * @removed: receives how many entries of the bound were used (NULL when the caller does not count), so a
 * caller with several folders can hand what is left of its bound on to the next.
 * Return: WPE_TREE_DROPPED when it is gone, WPE_TREE_NOT_THERE when the name leads to nothing, a link or a
 * folder that is not the one that was made (nothing is touched), -1 when something stayed.
 */
int wpe_tree_drop(const char *path, dev_t dev, ino_t ino, mode_t mode, long bound, char *lost, size_t lostn, long *removed);

/**
 * wpe_tree_identity - The identity of a folder just made, to give wpe_tree_drop later.
 * @path: the folder; @dev, @ino: receive its device and inode, taken with no link followed.
 * Return: 0, or -1 when the name is not a folder.
 */
int wpe_tree_identity(const char *path, dev_t *dev, ino_t *ino);

/**
 * wpe_tree_drop_below - Remove everything below the open folder @rootfd and keep the folder itself.
 * @rootfd: the folder (not closed here); @dev: its device, which the walk never leaves.
 * @bound, @lost, @removed: as for wpe_tree_drop.
 * Return: 0 when the folder is empty, -1 when something stayed.
 */
int wpe_tree_drop_below(int rootfd, dev_t dev, long bound, char *lost, size_t lostn, long *removed);

#endif
