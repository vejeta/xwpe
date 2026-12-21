/* we_pin.h -- the identity of a place a sandbox shows, taken without following a link.
 *
 * The view decides about paths, and bubblewrap binds whatever a path leads to
 * when it runs.  A program that can write the folder above a place can put a
 * link there in between, and the link's target shows inside with no mask.  The
 * pin is what the editor keeps of a place when the view is complete: the
 * device and inode of what the path leads to, found by walking the path one
 * name at a time and refusing every link on the way that the user could have
 * made.  The editor takes the pin when it plans, and the sandbox's first
 * process takes it again inside before it runs the command; a difference
 * means the place was replaced.
 *
 * One definition of "the place itself" is kept here, as static inline
 * functions, so the editor and the helper can never disagree about it.  No
 * descriptor outlives a call of the editor's side: a descriptor that reached
 * the command would be a way out of its folder.
 *
 * A link is followed only when the folder that holds it is not the user's:
 * not owned by the user and not writable to them (an ACL or a group counts).
 * That keeps /bin, /lib64 or a /home the system made a link working, and
 * refuses every link a program running as the user could have planted.  The
 * owner of the folder can always change its mode, so a folder of the user's
 * with mode 0555 is still the user's.
 *
 * Linux only (O_PATH).  Elsewhere WPE_PIN_AVAILABLE is 0 and nothing is pinned.
 */
#ifndef WE_PIN_H
#define WE_PIN_H

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_path.h"

#ifdef O_PATH
#define WPE_PIN_AVAILABLE 1
#else
#define WPE_PIN_AVAILABLE 0
#endif

/* The most links one walk follows (a loop of system links ends the walk with ELOOP). */
#define WPE_PIN_LINKS_MAX 40
/* The room for the names still to walk: the place's path and the target of one link. */
#define WPE_PIN_TODO_SIZE (2 * WPE_PATH_SIZE + 2)

/* The owner shown for a file whose real owner has no number in this user namespace (the default
   overflow user id). */
#define WPE_PIN_OVERFLOW_UID 65534

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

#if WPE_PIN_AVAILABLE

/**
 * wpe_pin_folder_is_the_users_as - The judgement of wpe_pin_folder_is_the_users for a given user.
 * @dirfd: the folder, opened with O_PATH; @euid: the user the editor runs as (a test gives 0).
 *
 * What the user gets: an editor run as the real root still starts.  Root can write every folder, so
 * for it the system's folders are those that root owns and that nobody else can write (no group or
 * other write bit): /bin, /lib64 and /usr stay followed, a folder a less privileged program can
 * write is not.  The owner the kernel shows for a folder that is not mapped into a user namespace
 * (WPE_PIN_OVERFLOW_UID, what root's folders look like to an editor that is root only inside one)
 * counts as root's.  A root-run editor cannot be protected from root itself; the class is about a
 * writer with less rights than the editor.
 * Return: 1 when the folder is the user's (links in it are not followed), 0 when it is the system's.
 */
static inline int wpe_pin_folder_is_the_users_as(int dirfd, uid_t euid)
{
 struct stat st;

 if (fstat(dirfd, &st) != 0)
  return 1;
 if (euid == 0)
  return !((st.st_uid == 0 || st.st_uid == WPE_PIN_OVERFLOW_UID) && !(st.st_mode & (S_IWGRP | S_IWOTH)));
 if (st.st_uid == euid)
  return 1;
 if (faccessat(dirfd, "", W_OK, AT_EMPTY_PATH | AT_EACCESS) == 0)
  return 1;
 return !(errno == EACCES || errno == EROFS || errno == EPERM);
}

/**
 * wpe_pin_folder_is_the_users - Could a program running as the user change what is in this folder?
 * @dirfd: the folder, opened with O_PATH.
 *
 * What the user gets: a link in a folder the user (or a program of theirs) could have written is
 * never followed, and a link the system made (/bin, /lib64) is.  Owned by the user is enough, as
 * the owner can chmod it.  Otherwise the answer is the kernel's: mode, ACL and groups.  An answer
 * the kernel cannot give counts as "the user's", the side that refuses.  Inside a user namespace the
 * host's root folders show as an unmapped owner and are the system's too.  For an editor run as the
 * real root see wpe_pin_folder_is_the_users_as.
 * Return: 1 when the folder is the user's (links in it are not followed), 0 when it is the system's.
 */
static inline int wpe_pin_folder_is_the_users(int dirfd)
{
 return wpe_pin_folder_is_the_users_as(dirfd, geteuid());
}

/**
 * wpe_pin_follow - Walk on through the link @linkfd: its target goes in front of the names still to walk.
 * @cur: the folder that holds the link, replaced by "/" when the target is absolute; @linkfd: the link,
 * opened with O_PATH; @todo: the names still to walk, receives the target in front of them.
 * Return: 0, or -1 with errno (ENAMETOOLONG when the new path does not fit).
 */
static inline int wpe_pin_follow(int *cur, int linkfd, char *todo)
{
 char target[WPE_PATH_SIZE], next[WPE_PIN_TODO_SIZE];
 ssize_t n = readlinkat(linkfd, "", target, WPE_PATH_MAX);

 if (n <= 0) {
  errno = n == 0 ? ENOENT : errno;
  return -1;
 }
 target[n] = '\0';
 if (WPE_FMT_WHOLE(next, "%s/%s", target, todo) != WPE_FMT_OK) {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(todo, next, strlen(next) + 1);
 if (target[0] != '/')
  return 0;
 close(*cur);
 *cur = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
 return *cur < 0 ? -1 : 0;
}

/**
 * wpe_pin_step - Take one name below @cur: a link is followed only when the system made it.
 * @cur: the folder to look in, replaced by what the name is (a name that is a link leaves it, or "/");
 * @name: one name of the walk; @links: how many links this walk followed; @todo: the names still to walk.
 * Return: 0, or -1 with errno (ELOOP for a link the user could have made, or too many links).  *@cur is
 * closed on every failure.
 */
static inline int wpe_pin_step(int *cur, const char *name, int *links, char *todo)
{
 struct stat st;
 int fd = openat(*cur, name, O_PATH | O_NOFOLLOW | O_CLOEXEC), rc;

 if (fd < 0 || fstat(fd, &st) != 0) {
  if (fd >= 0)
   close(fd);
  close(*cur);
  return -1;
 }
 if (!S_ISLNK(st.st_mode)) {
  close(*cur);
  *cur = fd;
  return 0;
 }
 if (wpe_pin_folder_is_the_users(*cur) || ++*links > WPE_PIN_LINKS_MAX) {
  close(fd);
  close(*cur);
  errno = ELOOP;
  return -1;
 }
 rc = wpe_pin_follow(cur, fd, todo);
 close(fd);
 if (rc != 0)
  close(*cur);
 return rc;
}

/**
 * wpe_pin_split - Cut the first name off @todo.
 * @todo: the names still to walk, receives what follows the name; @name: receives it (room for NAME_MAX + 1).
 * Return: 1 when a name was cut, 0 when none is left, -1 with errno for a name too long.
 */
static inline int wpe_pin_split(char *todo, char *name)
{
 const char *s = todo, *e;
 size_t n;

 while (*s == '/')
  s++;
 if (!*s)
  return 0;
 e = strchr(s, '/');
 n = e ? (size_t)(e - s) : strlen(s);
 if (n > WPE_NAME_MAX) {
  errno = ENAMETOOLONG;
  return -1;
 }
 memcpy(name, s, n);
 name[n] = '\0';
 memmove(todo, s + n, strlen(s + n) + 1);
 return 1;
}

/**
 * wpe_pin_open - Open the place @path names, without following a link the user could have made.
 * @path: an absolute path (the editor's real path of the place).
 *
 * What the user gets: a place is the folder or file the view planned, or it is refused.  The walk
 * starts at "/" and opens each name relative to the one before with O_PATH | O_NOFOLLOW |
 * O_CLOEXEC, so a link anywhere on the way (a folder above the place replaced by a link) is seen,
 * which lstat of the last name alone does not.  A link is followed only when the folder that holds
 * it is the system's (wpe_pin_folder_is_the_users).  ".." is not part of a place's path; the target
 * of a system link may use it.
 * Return: a close-on-exec descriptor of the place, or -1 with errno (ELOOP: a link the user could
 * have made; ENOENT: the place is gone; EINVAL: not an absolute path).
 */
static inline int wpe_pin_open(const char *path)
{
 char todo[WPE_PIN_TODO_SIZE], name[WPE_NAME_SIZE];
 int cur, links = 0, cut;

 if (!path || path[0] != '/' || strlen(path) >= sizeof todo) {
  errno = path && path[0] == '/' ? ENAMETOOLONG : EINVAL;
  return -1;
 }
 memcpy(todo, path, strlen(path) + 1);
 cur = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
 while (cur >= 0 && (cut = wpe_pin_split(todo, name)) != 0) {
  if (cut < 0 || (strcmp(name, "..") == 0 && links == 0)) {
   close(cur);
   errno = cut < 0 ? ENAMETOOLONG : EINVAL;
   return -1;
  }
  if (strcmp(name, ".") != 0 && wpe_pin_step(&cur, name, &links, todo) != 0)
   return -1;
 }
 return cur;
}

/**
 * wpe_pin_id - The identity of the place @path names, as wpe_pin_open finds it.
 * @path: an absolute path; @dev, @ino: receive the device and inode.
 * Return: 0, or -1 with errno as wpe_pin_open.  No descriptor is kept.
 */
static inline int wpe_pin_id(const char *path, unsigned long long *dev, unsigned long long *ino)
{
 struct stat st;
 int fd = wpe_pin_open(path), saved;

 if (fd < 0)
  return -1;
 if (fstat(fd, &st) != 0) {
  saved = errno;
  close(fd);
  errno = saved;
  return -1;
 }
 close(fd);
 *dev = (unsigned long long)st.st_dev;
 *ino = (unsigned long long)st.st_ino;
 return 0;
}

/**
 * wpe_pin_entry_path - The place an entry "DEV:INO:PATH" names.
 * @entry: one pin as the editor writes it for the helper.
 * Return: the path inside @entry, or NULL for text that is not an entry.
 */
static inline const char *wpe_pin_entry_path(const char *entry)
{
 const char *colon = strchr(entry, ':');

 colon = colon ? strchr(colon + 1, ':') : NULL;
 return colon ? colon + 1 : NULL;
}

#else /* no O_PATH: nothing is pinned */

static inline int wpe_pin_open(const char *path)
{
 (void)path;
 errno = ENOSYS;
 return -1;
}

static inline int wpe_pin_id(const char *path, unsigned long long *dev, unsigned long long *ino)
{
 (void)path;
 (void)dev;
 (void)ino;
 errno = ENOSYS;
 return -1;
}

static inline const char *wpe_pin_entry_path(const char *entry)
{
 (void)entry;
 return NULL;
}

#endif

#endif /* WE_PIN_H */
