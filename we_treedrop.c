/* we_treedrop.c -- the walk that removes a folder of the editor's own (see we_treedrop.h). */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_path.h"
#include "we_testseam.h"
#include "we_treedrop.h"

#define TREE_MOVE_NAME    "xwpe-deep-%ld"   /* a folder moved up from the walk's depth limit */
#define TREE_MOVE_TRIES   100000L           /* the names tried: a command can have taken some */

#define TREE_MODE_BITS    07777        /* the permission bits of a folder, with setuid, setgid and sticky */
#define TREE_IDENTITY_MASK 0777        /* the bits a folder is recognised by */

/** tree_lost - Say where a removal stopped (cut when the name is too long); always -1. */
static int tree_lost(char *lost, size_t n, const char *what)
{
 if (wpe_path_copy(lost, n, what) != 0)
  lost[0] = '\0';
 return -1;
}

/** One folder of the walk: its open stream, the name it has in its parent, and in the walk's root the number the
    next folder moved up is named with: no name is tried twice, however many folders are moved. */
typedef struct { DIR *d; char name[WPE_NAME_SIZE]; long moved; } TreeDropFrame;

/**
 * tree_open_child - Open the folder @name of an open folder, never through a link, never across a device.
 * @parent: the open folder; @name: the entry; @dev: the device of the walk.
 * Return: the descriptor, -1 with errno EACCES for a folder it may not enter, -2 for a link or another device.
 */
static int tree_open_child(int parent, const char *name, dev_t dev)
{
 struct stat st;
 int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

 if (fd < 0)
  return -1;
 if (fstat(fd, &st) != 0 || st.st_dev != dev) {
  close(fd);
  return -2;
 }
 return fd;
}

/**
 * tree_open_up - Give the user the bits on a folder the walk may not enter, by its name.
 * @parent: the open folder; @name: the entry; @dev: the device of the walk.
 * Return: 0 when the folder is the user's own, a folder, on that device and now has the user's bits, else -1.
 *
 * A link is never followed (the entry is read as it is, not through what it names), so only a
 * folder that lies in the tree can be reached.
 */
static int tree_open_up(int parent, const char *name, dev_t dev)
{
 struct stat st;

 if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
     st.st_dev != dev)
  return -1;
 return fchmodat(parent, name, (st.st_mode & TREE_MODE_BITS) | S_IRWXU, AT_SYMLINK_NOFOLLOW);
}

/**
 * tree_own_bits - Make sure the user may enter, read and empty the open folder @fd.
 * @fd: the folder; @dev: the device of the walk.
 * Return: 0, or -1 when its bits cannot be given.
 *
 * What the user gets: a folder a hook made read-only in its private copy (a module cache is 0555) does not
 * keep the copy on the disk; only the user's own folders on the walk's device are touched, never a file.
 */
static int tree_own_bits(int fd, dev_t dev)
{
 struct stat st;

 if (fstat(fd, &st) != 0 || st.st_dev != dev)
  return -1;
 if (st.st_uid != geteuid() || (st.st_mode & S_IRWXU) == S_IRWXU)
  return 0;
 return fchmod(fd, (st.st_mode & TREE_MODE_BITS) | S_IRWXU);
}

/** tree_step_into - Open the folder entry @name for the walk, the user's bits on it first. */
static int tree_step_into(int parentfd, const char *name, dev_t dev)
{
 int fd = tree_open_child(parentfd, name, dev);

 if (fd == -1 && errno == EACCES && tree_open_up(parentfd, name, dev) == 0)
  fd = tree_open_child(parentfd, name, dev);
 if (fd >= 0 && tree_own_bits(fd, dev) != 0) {
  close(fd);
  return -1;
 }
 return fd;
}

/** tree_frame_push - Start walking the folder open at @fd as @name of its parent. */
static int tree_frame_push(TreeDropFrame *frames, int *depth, int fd, const char *name)
{
 TreeDropFrame *f = &frames[*depth];

 f->moved = 0;
 f->d = fdopendir(fd);
 if (!f->d) {
  close(fd);
  return -1;
 }
 if (wpe_path_copy(f->name, sizeof f->name, name) != 0)
  return -1;
 (*depth)++;
 return 0;
}

/**
 * tree_move_up - Move the folder @name of the folder on top of the walk up to the walk's root, under a free name.
 * @frames: the walk's folders; @depth: how many; @dev: its device; @name: the folder.
 * Return: 0, or -1 when it cannot be moved.
 *
 * What the user gets: no tree is too deep to be removed.  The folder is renamed, never followed: the walk
 * reads it again as an entry of its root, with every check an entry has.  A folder can only be moved by
 * one who may write in it, so it is given the user's bits first.
 */
static int tree_move_up(TreeDropFrame *frames, int depth, dev_t dev, const char *name)
{
 int parentfd = dirfd(frames[depth - 1].d), fd = tree_step_into(parentfd, name, dev);
 char to[WPE_NAME_SIZE];
 long n;

 if (fd < 0)
  return -1;
 close(fd);
 if (wpe_test_fault_count(WPE_TEST_FAULT_TREE_MOVE_REFUSED) != 0)
  return -1;
 for (n = 0; n < TREE_MOVE_TRIES; n++) {
  if (WPE_FMT_WHOLE(to, TREE_MOVE_NAME, frames[0].moved++) != WPE_FMT_OK)
   return -1;
  if (renameat(parentfd, name, dirfd(frames[0].d), to) == 0)
   return 0;
  if (errno != EEXIST && errno != ENOTEMPTY && errno != ENOTDIR && errno != EISDIR)
   return -1;                              /* not a taken name: the system will not move this folder */
 }
 return -1;
}

/** tree_entry - Remove one entry of the folder on top of the walk, or open it as the next folder. */
static int tree_entry(TreeDropFrame *frames, int *depth, dev_t dev, const char *name, char *lost, size_t lostn)
{
 int parentfd = dirfd(frames[*depth - 1].d), fd;
 struct stat st;

 if (fstatat(parentfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
  return 0;                                  /* gone already */
 if (!S_ISDIR(st.st_mode))
  return unlinkat(parentfd, name, 0) == 0 || errno == ENOENT ? 0 : tree_lost(lost, lostn, name);
 if (st.st_dev != dev)
  return tree_lost(lost, lostn, name);
 if (*depth >= WPE_TREE_DROP_DEPTH)
  return tree_move_up(frames, *depth, dev, name) == 0 ? 0 : tree_lost(lost, lostn, name);
 fd = tree_step_into(parentfd, name, dev);
 if (fd == -1 && errno == ENOENT)
  return 0;                                  /* another removal of this tree took it */
 if (fd < 0 || tree_frame_push(frames, depth, fd, name) != 0)
  return tree_lost(lost, lostn, name);
 return 0;
}

/** tree_pop - The folder on top is empty: close it and remove its name from its parent. */
static int tree_pop(TreeDropFrame *frames, int *depth, char *lost, size_t lostn)
{
 TreeDropFrame *top = &frames[*depth - 1];
 char name[WPE_NAME_SIZE];
 int rc = 0;

 if (wpe_path_copy(name, sizeof name, top->name) != 0)
  name[0] = '\0';
 closedir(top->d);
 (*depth)--;
 if (*depth > 0 && unlinkat(dirfd(frames[*depth - 1].d), name, AT_REMOVEDIR) != 0 && errno != ENOENT)
  rc = tree_lost(lost, lostn, name);
 return rc;
}

/** tree_has_entries - Does the folder on top still hold a name (after a rescan)? */
static int tree_has_entries(DIR *d)
{
 struct dirent *e;

 rewinddir(d);
 while ((e = readdir(d)) != NULL)
  if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) {
   rewinddir(d);                             /* the walk reads it again from its start */
   return 1;
  }
 return 0;
}

/**
 * wpe_tree_drop_below - See we_treedrop.h.
 *
 * Every entry is a name opened or removed relative to the folder above it with no link followed, so
 * what is removed lies below the folder whatever its folders held.  Each folder of the user's own
 * is given the user's bits before it is read (tree_step_into).
 */
int wpe_tree_drop_below(int rootfd, dev_t dev, long bound, char *lost, size_t lostn, long *removed)
{
 TreeDropFrame frames[WPE_TREE_DROP_DEPTH];
 struct dirent *e;
 long budget = bound > 0 ? bound : WPE_TREE_DROP_MAX, first = budget;
 int depth = 0, rc = 0, dupfd = dup(rootfd);

 if (removed)
  *removed = 0;
 if (dupfd < 0 || tree_frame_push(frames, &depth, dupfd, "") != 0)
  return -1;
 while (depth > 0 && rc == 0) {
  e = readdir(frames[depth - 1].d);
  if (!e) {
   if (!tree_has_entries(frames[depth - 1].d))
    rc = tree_pop(frames, &depth, lost, lostn);
   continue;
  }
  if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
   continue;
  if (--budget < 0) {
   rc = tree_lost(lost, lostn, e->d_name);
   break;
  }
  rc = tree_entry(frames, &depth, dev, e->d_name, lost, lostn);
 }
 while (depth > 0)
  closedir(frames[--depth].d);
 if (removed)
  *removed = first - (budget < 0 ? 0 : budget);
 return rc;
}

/** tree_unlink_name - Remove the (empty) folder at @path from its parent; -1 and @lost when it stays. */
static int tree_unlink_name(const char *path, char *lost, size_t lostn)
{
 char parent[WPE_PATH_SIZE], *slash;
 int pfd, rc;

 if (wpe_path_copy(parent, sizeof parent, path) != 0 || !(slash = strrchr(parent, '/')) || slash == parent)
  return -1;
 *slash = '\0';
 pfd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (pfd < 0)
  return -1;
 rc = unlinkat(pfd, slash + 1, AT_REMOVEDIR);
 close(pfd);
 return rc != 0 ? tree_lost(lost, lostn, path) : 0;
}

/**
 * wpe_tree_identity - See we_treedrop.h.
 *
 * What the user gets: the folder the editor made at its start is removed at its end only if the name
 * still leads to that same folder, so this takes the identity once, at the making.
 */
int wpe_tree_identity(const char *path, dev_t *dev, ino_t *ino)
{
 struct stat st;

 if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode))
  return -1;
 *dev = st.st_dev;
 *ino = st.st_ino;
 return 0;
}

/**
 * tree_head_not_there - Is a failed open of the head because its name no longer leads to a folder?
 * @path: the head; @err: the errno of the open that never follows a link.
 * Return: 1 when nothing, a link or a file stands at the name, else 0.
 *
 * What the user gets: a link put where the editor's folder was is left alone
 * on every system and is not reported as a removal that stopped.  The name is
 * looked at again rather than the errno trusted alone: an open with
 * O_NOFOLLOW refuses a link with ELOOP on Linux and OpenBSD, EMLINK on
 * FreeBSD and EFTYPE on NetBSD.
 */
static int tree_head_not_there(const char *path, int err)
{
 struct stat st;

 if (err == ENOENT || err == ELOOP || err == ENOTDIR)
  return 1;
 if (lstat(path, &st) != 0)
  return errno == ENOENT;
 return !S_ISDIR(st.st_mode);
}

/**
 * wpe_tree_drop - See we_treedrop.h.
 *
 * What the user gets: a folder is removed only when the name still leads to the folder the editor
 * made: a link put there, a folder of another owner or another folder at that name is left alone.
 */
int wpe_tree_drop(const char *path, dev_t dev, ino_t ino, mode_t mode, long bound, char *lost, size_t lostn, long *removed)
{
 struct stat st;
 int fd, rc;

 lost[0] = '\0';
 if (removed)
  *removed = 0;
 fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (fd < 0 && tree_head_not_there(path, errno))
  return WPE_TREE_NOT_THERE;
 if (fd < 0)
  return tree_lost(lost, lostn, path);
 if (fstat(fd, &st) != 0 || st.st_uid != geteuid() || (st.st_mode & TREE_IDENTITY_MASK) != mode ||
     st.st_dev != dev || st.st_ino != ino) {
  close(fd);
  return WPE_TREE_NOT_THERE;                 /* not the folder that was made: not ours to remove */
 }
 rc = wpe_tree_drop_below(fd, dev, bound, lost, lostn, removed);
 close(fd);
 if (rc != 0 || tree_unlink_name(path, lost, lostn) != 0)
  return -1;
 return WPE_TREE_DROPPED;
}
