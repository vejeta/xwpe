/* we_seen.c -- the one owner of "is this the object I saw" (see we_seen.h). */
#include "we_seen.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#define WPE_PLATFORM_WANTS_MOUNT_TABLE
#define WPE_PLATFORM_WANTS_FOLDER_WAY   /* a folder that is only gone through (wpe_seen_place_folder) */
#include "we_fmt.h"
#include "we_path.h"
#include "we_platform.h"
#include "we_testseam.h"

#if WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_F_TYPE
#include <sys/vfs.h>
#elif WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_FSTYPENAME
#include <sys/param.h>
#include <sys/mount.h>
#elif WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_STATVFS
#include <sys/statvfs.h>
#endif

#define SEEN_MOUNT_LINE 8192       /* the longest line of the table of mounts that is read whole */

/* Whether this system has statx with a birth time, and which member of a
   struct stat carries one, are facts of we_platform.h. */
#define WPE_SEEN_USE_STATX WPE_PLATFORM_STATX_BTIME

/** The twelve bits of a mode: permissions, setuid, setgid and sticky. */
#define WPE_SEEN_MODE_BITS 07777

/* ---- recording a look ---------------------------------------------- */

/* The FNV-1a basis and prime of the fold below. */
#define SEEN_FOLD_BASIS 14695981039346656037UL
#define SEEN_FOLD_PRIME 1099511628211UL

/**
 * seen_fold_long - Fold one number into a fold.
 * @h: the fold so far; @v: the number.  Return: the new fold.
 */
static unsigned long seen_fold_long(unsigned long h, long v)
{
 unsigned char b[sizeof v];
 size_t i;

 memcpy(b, &v, sizeof v);
 for (i = 0; i < sizeof b; i++)
  h = (h ^ b[i]) * SEEN_FOLD_PRIME;
 return(h);
}

/**
 * wpe_seen_fold - Fold what a look found (object, size, times) into one number.
 * @seed: the fold so far, 0 to start; @s: the record.
 *
 * What the user gets: a caller that must know "is this file as I saw it" with
 * one number (the assistant's loop detector) gets it from the owner of the
 * fields, which no other file reads.  A record that saw nothing folds to the
 * seed's own mark, so a file that appears or goes is a change.
 * Return: the new fold, never 0.
 */
unsigned long wpe_seen_fold(unsigned long seed, const WpeSeen *s)
{
 unsigned long h = seed ? seed : SEEN_FOLD_BASIS;

 h = seen_fold_long(h, s->known);
 if (s->known) {
  h = seen_fold_long(h, (long)s->seen_dev);
  h = seen_fold_long(h, (long)s->seen_ino);
  h = seen_fold_long(h, (long)s->seen_size);
  h = seen_fold_long(h, (long)s->seen_mtime.tv_sec);
  h = seen_fold_long(h, (long)s->seen_mtime.tv_nsec);
  h = seen_fold_long(h, (long)s->seen_ctime.tv_sec);
  h = seen_fold_long(h, (long)s->seen_ctime.tv_nsec);
 }
 return(h ? h : 1);
}

/**
 * wpe_seen_forget - Make a record say "nothing was seen".
 *
 * A window that has read no file, or whose file is gone, holds a forgotten
 * record, and no later object is ever taken for it.
 */
void wpe_seen_forget(WpeSeen *s)
{
 memset(s, 0, sizeof *s);
}

/**
 * wpe_seen_make_stale - Keep a record but make it one that no object will match.
 *
 * A window whose file could not be shown again (too large, unreadable, gone) still knows it had read a file,
 * but what it holds is out of date: with no device and number any look finds another object, so the next
 * Save asks as it does for a change made outside.  An unknown record is left as it is.
 */
void wpe_seen_make_stale(WpeSeen *s)
{
 if (!s->known) return;
 s->seen_dev = 0;
 s->seen_ino = 0;
}

/** wpe_seen_is_stale - Was this record made one that no object will match? */
int wpe_seen_is_stale(const WpeSeen *s)
{
 return(s->known != 0 && s->seen_dev == 0 && s->seen_ino == 0);
}

/**
 * wpe_seen_known - Does this record describe an object?
 *
 * Lets a caller ask whether the window read a file at all, without reading
 * the record's members.
 */
int wpe_seen_known(const WpeSeen *s)
{
 return(s->known != 0);
}

/**
 * wpe_seen_kind - The kind of object a record describes (S_IFMT bits).
 *
 * Lets a caller tell "a link took the name" from "a file took the name"
 * for the sentence it shows, without reading the record's members.
 */
mode_t wpe_seen_kind(const WpeSeen *s)
{
 return(s->seen_kind);
}

/**
 * wpe_seen_mode - The twelve permission and special bits a look found.
 *
 * Lets a caller that wants a file's bits (the revert's record of them) read
 * them from the very look that proved the object, not from a second stat.
 */
mode_t wpe_seen_mode(const WpeSeen *s)
{
 return(s->seen_mode);
}

/**
 * wpe_seen_nlink - How many names the object had when the look was made.
 *
 * Lets the assistant's question about a file with several names be asked
 * from the one look that found the file, not from a second stat of the name.
 */
nlink_t wpe_seen_nlink(const WpeSeen *s)
{
 return(s->seen_nlink);
}

/**
 * wpe_seen_size - How many bytes the object had when the look was made.
 *
 * Lets the checkpoint tell that a new file cannot be a byte copy of a file the
 * run removed (the sizes differ) without reading the record's members.  The
 * size proves nothing about identity: it only rules a copy out, never in.
 */
off_t wpe_seen_size(const WpeSeen *s)
{
 return(s->seen_size);
}

/**
 * wpe_seen_same_text_stamps - Do two looks agree on the size and the time of the text?
 * @a, @b: two looks, at the same file at two times.
 * Return: 1 when the size and the modification time (to the nanosecond the
 * system reports) are equal.  The change time is not compared: a program
 * that only changes a mode has not changed the text.  Says nothing of
 * identity.
 */
int wpe_seen_same_text_stamps(const WpeSeen *a, const WpeSeen *b)
{
 return(a->seen_size == b->seen_size &&
        a->seen_mtime.tv_sec == b->seen_mtime.tv_sec &&
        a->seen_mtime.tv_nsec == b->seen_mtime.tv_nsec);
}

/**
 * wpe_seen_coarse_time - Does the look's modification time carry no fraction of a second?
 * @s: a look.
 * Return: 1 when it has none, so two writes in one second cannot be told
 * apart by it (a file system with one-second times).
 */
int wpe_seen_coarse_time(const WpeSeen *s)
{
 return(s->seen_mtime.tv_nsec == 0);
}

/**
 * wpe_seen_object_key - The device and number a look names.
 * @s: a look; @dev, @ino: receive them.
 * Return: 1 when the look is of an object, else 0.
 *
 * For a table of what the editor did to an object, keyed by the pair.  The
 * pair alone proves nothing (wpe_seen_judge does); it names the entry.
 */
int wpe_seen_object_key(const WpeSeen *s, unsigned long long *dev, unsigned long long *ino)
{
 if (!s->known)
  return(0);
 *dev = (unsigned long long)s->seen_dev;
 *ino = (unsigned long long)s->seen_ino;
 return(1);
}

/**
 * wpe_seen_mtime - When the object's contents were last changed, in whole seconds.
 *
 * Lets a listing show the date of an entry it looked at without reading the
 * record's members.  The time proves nothing about identity.
 */
time_t wpe_seen_mtime(const WpeSeen *s)
{
 return(s->seen_mtime.tv_sec);
}

/* A system with neither statx nor a birth member in struct stat (OpenBSD) takes no birth, so the
   function that keeps one and the hook that drops one have no caller there. */
#define WPE_SEEN_TAKES_BIRTH (WPE_SEEN_USE_STATX || WPE_PLATFORM_STAT_BIRTH != WPE_PLATFORM_STAT_BIRTH_NONE)

#if WPE_SEEN_TAKES_BIRTH
/**
 * seen_test_drops_birth - Does the test hook ask every look to drop the birth?
 *
 * The seam seen-no-birth lets a row on Linux play a system without a
 * birth time.  It is a test hook only: without births an answer moves from
 * SAME or OTHER to UNSURE, and a pair that differed only in its births
 * (UNSURE with them) is SAME without them.  Every look asks, so two records
 * never differ in birth because one route ignored it.
 */
static int seen_test_drops_birth(void)
{
 return(wpe_test_fault_count(WPE_TEST_FAULT_SEEN_NO_BIRTH) != 0);
}
#endif

#if WPE_SEEN_USE_STATX
/**
 * seen_test_plays_back_only - Does the test hook ask every statx birth to count as back-only?
 *
 * The seam seen-birth-back-only lets a row on Linux play FreeBSD, where
 * the owner of a file can move its birth back and no call moves it forward.
 * It is read by seen_fill_statx only, the one route whose birth is the
 * kernel's; the stat route already reports the system's own class.  It cannot
 * weaken a guard: it moves one answer of wpe_seen_judge_contradicted from
 * UNSURE to OTHER, and that question has one caller.
 */
static int seen_test_plays_back_only(void)
{
 return(wpe_test_fault_count(WPE_TEST_FAULT_SEEN_BIRTH_BACK_ONLY) != 0);
}
#endif /* WPE_SEEN_USE_STATX */

/**
 * seen_fill_common - Copy the members every system reports from a stat.
 *
 * The birth time is left out: it is added by the look that has one.
 */
static void seen_fill_common(WpeSeen *s, const struct stat *st)
{
 wpe_seen_forget(s);
 s->known = 1;
 s->seen_kind = st->st_mode & S_IFMT;
 s->seen_dev = st->st_dev;
 s->seen_ino = st->st_ino;
 s->seen_uid = st->st_uid;
 s->seen_gid = st->st_gid;
 s->seen_mode = st->st_mode & WPE_SEEN_MODE_BITS;
 s->seen_size = st->st_size;
 s->seen_nlink = st->st_nlink;
 s->seen_ctime = WPE_STAT_CTIM(st);
 s->seen_mtime = WPE_STAT_MTIM(st);
}

#if WPE_SEEN_TAKES_BIRTH
/**
 * seen_set_birth - Keep a birth time the system reported, if it is a real one.
 * @trust: who can move that time on this system, and which way.
 *
 * A birth of zero seconds and zero nanoseconds, or of -1, counts as none:
 * some systems print that for a file system that has no birth time.  Only a
 * system with statx or a birth member in struct stat has a caller (OpenBSD has
 * neither).
 */
static void seen_set_birth(WpeSeen *s, const struct timespec *birth, WpeSeenBirthTrust trust)
{
 if (seen_test_drops_birth())
  return;
 if (birth->tv_sec == 0 && birth->tv_nsec == 0)
  return;
 if (birth->tv_sec == -1)
  return;
 s->seen_has_birth = 1;
 s->seen_birth_trust = trust;
 s->seen_birth = *birth;
}
#endif

/**
 * WPE_PLATFORM_BIRTH_TRUST - The trust class of a birth a struct stat carries, a build fact.
 *
 * Kept here beside seen_take_stat_birth so we_platform.h names no type of the
 * judge.  When unsure the class is ANY_WAY, the weaker one.
 */
#if WPE_PLATFORM_STAT_BIRTH == WPE_PLATFORM_STAT_BIRTH_NONE
# define WPE_PLATFORM_BIRTH_TRUST WPE_SEEN_BIRTH_KERNEL   /* no birth is ever compared */
#elif WPE_PLATFORM_BIRTH_BACK_ONLY
# define WPE_PLATFORM_BIRTH_TRUST WPE_SEEN_BIRTH_BACK_ONLY
#else
# define WPE_PLATFORM_BIRTH_TRUST WPE_SEEN_BIRTH_ANY_WAY
#endif

/**
 * seen_take_stat_birth - Add the birth time a struct stat carries, if it has one.
 *
 * FreeBSD, NetBSD and macOS give it in the stat itself, and there its owner
 * can set it, so a differing birth is not proof (see wpe_seen_judge).  On
 * Linux the members do not exist: the birth comes from statx.
 */
static void seen_take_stat_birth(WpeSeen *s, const struct stat *st)
{
#if WPE_PLATFORM_STAT_BIRTH == WPE_PLATFORM_STAT_BIRTHTIM
 seen_set_birth(s, &st->st_birthtim, WPE_PLATFORM_BIRTH_TRUST);
#elif WPE_PLATFORM_STAT_BIRTH == WPE_PLATFORM_STAT_BIRTHTIMESPEC
 seen_set_birth(s, &st->st_birthtimespec, WPE_PLATFORM_BIRTH_TRUST);
#else
 (void)s;
 (void)st;
#endif
}

/**
 * seen_fill_stat - Record a stat the system gave, with its birth if the stat has one.
 */
static void seen_fill_stat(WpeSeen *s, const struct stat *st)
{
 seen_fill_common(s, st);
 seen_take_stat_birth(s, st);
}

/**
 * wpe_seen_from_stat - Record a stat a test already has.
 *
 * FOR TESTS ONLY.  The record has no birth time, so on Linux a touched file
 * falls to "unsure" by the judge's last step.  A caller that remembers an
 * object takes it with wpe_seen_look_fd, _name or _at, which ask for the
 * birth time.
 */
void wpe_seen_from_stat(WpeSeen *s, const struct stat *st)
{
 seen_fill_common(s, st);
}

#if WPE_SEEN_USE_STATX

/**
 * seen_fill_statx - Record what statx reported, with the birth if its mask says so.
 *
 * statx names a birth time only for the objects whose file system keeps one,
 * so the mask of each object decides and no list of file systems is needed.
 * On the local file systems (ext4, xfs, btrfs, f2fs, tmpfs) only the kernel
 * sets that time, so a differing birth is proof of another object.  On cifs
 * and FUSE a client or server can set it, which this does not tell apart.
 */
static void seen_fill_statx(WpeSeen *s, const struct statx *sx)
{
 struct timespec birth;

 wpe_seen_forget(s);
 s->known = 1;
 s->seen_kind = sx->stx_mode & S_IFMT;
 s->seen_dev = makedev(sx->stx_dev_major, sx->stx_dev_minor);
 s->seen_ino = (ino_t)sx->stx_ino;
 s->seen_uid = sx->stx_uid;
 s->seen_gid = sx->stx_gid;
 s->seen_mode = sx->stx_mode & WPE_SEEN_MODE_BITS;
 s->seen_size = (off_t)sx->stx_size;
 s->seen_nlink = (nlink_t)sx->stx_nlink;
 s->seen_ctime.tv_sec = (time_t)sx->stx_ctime.tv_sec;
 s->seen_ctime.tv_nsec = (long)sx->stx_ctime.tv_nsec;
 s->seen_mtime.tv_sec = (time_t)sx->stx_mtime.tv_sec;
 s->seen_mtime.tv_nsec = (long)sx->stx_mtime.tv_nsec;
 if ((sx->stx_mask & STATX_BTIME) == 0)
  return;
 birth.tv_sec = (time_t)sx->stx_btime.tv_sec;
 birth.tv_nsec = (long)sx->stx_btime.tv_nsec;
 if (seen_test_plays_back_only())
  seen_set_birth(s, &birth, WPE_SEEN_BIRTH_BACK_ONLY);
 else
  seen_set_birth(s, &birth, WPE_SEEN_BIRTH_KERNEL);
}

/**
 * seen_statx_unavailable - Is this statx error about the call, not the object?
 *
 * ENOSYS is a kernel without statx, EPERM a container's seccomp filter that
 * refuses it.  Neither says anything about the file, so the look goes on with
 * fstat and has no birth time.  ENOENT, ENOTDIR, ELOOP, EACCES and EBADF are
 * the object's own and stand.
 */
static int seen_statx_unavailable(int err)
{
 return(err == ENOSYS || err == EPERM);
}

/**
 * seen_statx_at - Look at a directory entry with statx.
 * @flags: AT_SYMLINK_NOFOLLOW or AT_EMPTY_PATH, as the caller needs.
 *
 * Return: 0 with @s recorded, -1 with errno set, or 1 when statx is not
 * available here and the caller must use stat.
 */
static int seen_statx_at(int dirfd, const char *leaf, int flags, WpeSeen *s)
{
 struct statx sx;

 if (statx(dirfd, leaf, flags, STATX_BASIC_STATS | STATX_BTIME, &sx) == 0)
 {
  seen_fill_statx(s, &sx);
  return(0);
 }
 if (seen_statx_unavailable(errno))
  return(1);
 wpe_seen_forget(s);
 return(-1);
}

/** seen_statx_mount - Record @leaf when it is a mount point, from what the kernel
 * holds, without a word to the mount.  Return: 1 when recorded, else 0. */
static int seen_statx_mount(int dirfd, const char *leaf, int flags, WpeSeen *s)
{
#if defined(AT_STATX_DONT_SYNC) && defined(STATX_ATTR_MOUNT_ROOT)
 struct statx sx;

 if (statx(dirfd, leaf, flags | AT_STATX_DONT_SYNC, STATX_BASIC_STATS | STATX_BTIME, &sx) != 0 ||
     (sx.stx_attributes & STATX_ATTR_MOUNT_ROOT) == 0)
  return(0);
 seen_fill_statx(s, &sx);
 return(1);
#else
 (void)dirfd; (void)leaf; (void)flags; (void)s;
 return(0);
#endif
}

#endif /* WPE_SEEN_USE_STATX */

/**
 * seen_stat_fd - Look at a descriptor with fstat and record it.
 *
 * Return: 0, or -1 with errno set and @s forgotten.
 */
static int seen_stat_fd(int fd, WpeSeen *s)
{
 struct stat st;

 if (fstat(fd, &st) != 0)
 {
  wpe_seen_forget(s);
  return(-1);
 }
 seen_fill_stat(s, &st);
 return(0);
}

/**
 * seen_stat_at - Look at a directory entry with fstatat and record it.
 *
 * Return: 0, or -1 with errno set and @s forgotten.
 */
static int seen_stat_at(int dirfd, const char *leaf, int follow, WpeSeen *s)
{
 struct stat st;
 int flags = follow ? 0 : AT_SYMLINK_NOFOLLOW;

 if (fstatat(dirfd, leaf, &st, flags) != 0)
 {
  wpe_seen_forget(s);
  return(-1);
 }
 seen_fill_stat(s, &st);
 return(0);
}

/**
 * wpe_seen_look_fd - Record the object a descriptor holds.
 *
 * Used right after a file is opened or written, so the record is of the
 * object the editor itself holds and a later Save can tell it from a file
 * that took the name.  Return: 0, or -1 with errno set and @s forgotten.
 */
int wpe_seen_look_fd(int fd, WpeSeen *s)
{
#if WPE_SEEN_USE_STATX
 int rc = seen_statx_at(fd, "", AT_EMPTY_PATH, s);

 if (rc <= 0)
  return(rc);
#endif
 return(seen_stat_fd(fd, s));
}

/**
 * wpe_seen_folder_below - Go down from an open folder, one part at a time, never through a link.
 * @rootfd: the folder to begin in; @rel_dir/@len: the folders below it, none for @rootfd itself;
 * @as: how each is opened: O_RDONLY, or WPE_PLATFORM_FOLDER_WAY for one that is only a way;
 * @by_link: receives 1 when a part of the way is a link.
 * Return: the descriptor of the last one, or -1 with errno set (ENOENT for one that is not there).
 *
 * Each system has its own errno for a link met by an open, so the name is looked at instead.
 */
int wpe_seen_folder_below(int rootfd, const char *rel_dir, size_t len, int as, int *by_link)
{
 char part[WPE_PATH_SIZE];
 const char *p = rel_dir, *stop = rel_dir + len, *end;
 int fd = fcntl(rootfd, F_DUPFD_CLOEXEC, 0), next, err;
 struct stat st;

 *by_link = 0;
 while (fd >= 0 && p < stop)
 {
  end = memchr(p, '/', (size_t)(stop - p));
  if (end == NULL)
   end = stop;
  if (end == p || (size_t)(end - p) >= sizeof part)
  {
   close(fd);
   errno = EINVAL;
   return(-1);
  }
  memcpy(part, p, (size_t)(end - p));
  part[end - p] = '\0';
  next = openat(fd, part, as | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  err = errno;
  if (next < 0)
   *by_link = (fstatat(fd, part, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
  close(fd);
  errno = err;
  fd = next;
  p = end < stop ? end + 1 : end;
 }
 return(fd);
}

/**
 * wpe_seen_place_folder - Open the folder of a place that was resolved and judged, following no link.
 * @real: the place, absolute, with no link left in it; @leaf: receives its name in the folder, a part
 * of @real; @by_link: receives 1 when a folder on the way is a link now.
 * Return: the descriptor, for names in the folder only, or -1 with errno set.
 *
 * What the user gets: a program that puts a link in place of a folder after the editor judged a file
 * cannot lead the editor to another one.  A resolved place has no link in it, so a link met here was
 * put there since; the user's own links were followed when the place was resolved and go on working.
 * Where the system opens a folder as a way only, one that cannot be read is still gone through.
 */
int wpe_seen_place_folder(const char *real, const char **leaf, int *by_link)
{
 const char *slash = strrchr(real, '/');
 int root, fd, err;

 *by_link = 0;
 if (real[0] != '/' || slash[1] == '\0')
 {
  errno = EINVAL;
  return(-1);
 }
 *leaf = slash + 1;
 root = open("/", WPE_PLATFORM_FOLDER_WAY | O_DIRECTORY | O_CLOEXEC);
 if (root < 0 || slash == real)
  return(root);
 fd = wpe_seen_folder_below(root, real + 1, (size_t)(slash - real) - 1, WPE_PLATFORM_FOLDER_WAY, by_link);
 err = errno;
 close(root);
 errno = err;
 return(fd);
}

/**
 * wpe_seen_look_at - Record a directory entry, relative to a folder held open.
 * @follow: 1 to look at what a link leads to, 0 at the name itself.
 *
 * The path-walk owner looks at a leaf through its parent folder with this, so
 * no component is looked up by name a second time.
 * Return: 0, or -1 with errno set and @s forgotten.
 */
int wpe_seen_look_at(int dirfd, const char *leaf, int follow, WpeSeen *s)
{
#if WPE_SEEN_USE_STATX
 int rc = seen_statx_at(dirfd, leaf, follow ? 0 : AT_SYMLINK_NOFOLLOW, s);

 if (rc <= 0)
  return(rc);
#endif
 return(seen_stat_at(dirfd, leaf, follow, s));
}

/**
 * wpe_seen_one_entry - Do two spellings name one entry of a folder now?
 * @dirfd: the folder, open, or AT_FDCWD; @a/@b: the two names.
 *
 * What the user gets: on a disk that takes "Notes.txt" and "notes.txt" for one name (macOS) his file is known under
 * either.  A file with a second name (a hard link) has two entries: where that can be, the answer is no.
 */
int wpe_seen_one_entry(int dirfd, const char *a, const char *b)
{
 WpeSeen x, y;

 if (wpe_seen_look_at(dirfd, a, 0, &x) != 0 || wpe_seen_look_at(dirfd, b, 0, &y) != 0)
  return(0);
 if (wpe_seen_judge(&x, &y) != WPE_SEEN_SAME)
  return(0);
 return(S_ISDIR(wpe_seen_kind(&x)) || wpe_seen_nlink(&x) == 1);
}

/** One mount of the table, as the owner reads it. */
typedef struct
{
 const char *point, *kind;
 long number;     /* of its file system, where the table is a list; 0: not told */
} SeenMount;

typedef void (*SeenMountEach)(const SeenMount *m, void *data);

#if WPE_PLATFORM_MOUNT_TABLE
/** seen_kind_is_local - Does this machine's own kernel keep a file system of @kind?
 *
 * Every kind that is not named here is asked: a network one, a FUSE one, autofs
 * (a look at it may mount a network folder) and overlay (its layers may lie on
 * a network folder).  The kind says nothing of what lies under the disk: an ext4
 * on a loop file of a network folder, or on a disk served over the network,
 * can still fall silent.  That is rare, and such a mount is not asked.
 */
static int seen_kind_is_local(const char *kind)
{
 static const char *const local[] = {
#if WPE_PLATFORM_MOUNT_LIST
  /* The names of macOS and the BSDs; no network or FUSE kind has one of them. */
  "apfs", "hfs", "ufs", "ffs", "lfs", "zfs", "hammer", "hammer2", "ext2fs", "msdos", "msdosfs", "exfat", "ntfs", "cd9660", "udf",
  "tmpfs", "mfs", "devfs", "procfs", "fdescfs", "kernfs", "ptyfs"
#else
  "ext2", "ext3", "ext4", "xfs", "btrfs", "zfs", "f2fs", "jfs", "reiserfs", "bcachefs", "nilfs2",
  "vfat", "msdos", "exfat", "ntfs3", "iso9660", "udf", "squashfs", "erofs",
  "tmpfs", "ramfs", "devtmpfs", "devpts", "proc", "sysfs", "cgroup2"
#endif
 };
 size_t i;

 for (i = 0; i < sizeof local / sizeof local[0]; i++)
  if (strcmp(kind, local[i]) == 0)
   return(1);
 return(0);
}

/** seen_lies_below - Is @path the folder @point or something in it? */
static int seen_lies_below(const char *path, const char *point)
{
 size_t len = strlen(point);

 if (strcmp(point, "/") == 0)
  return(1);
 return(strncmp(path, point, len) == 0 && (path[len] == '/' || path[len] == '\0'));
}

#if WPE_PLATFORM_MOUNT_LIST

#define SEEN_LIST_SPARE  8      /* mounts that may appear between the count and the read */
#define SEEN_TAKEN_MOST  512    /* mounts a walking child keeps */
#define SEEN_LIST_KEPT_S 1      /* a list of folder entries is told by a table this old at most */
#define SEEN_NUMBER_HALF 32     /* bits of one word of a file system's number */

/** seen_list_number - The number of the file system of @e, 0 where the system keeps it to itself. */
static long seen_list_number(const WPE_PLATFORM_MOUNT_ENTRY *e)
{
 unsigned long long low = (unsigned int)WPE_PLATFORM_MOUNT_FSID(e, 0);
 unsigned long long high = (unsigned int)WPE_PLATFORM_MOUNT_FSID(e, 1);

 return((long)((high << SEEN_NUMBER_HALF) | low));
}

/** seen_list_read - The kernel's table of mounts, asked without waiting for any of them.
 * Return: how many, with @all to be freed; -1 when it cannot be read. */
static int seen_list_read(WPE_PLATFORM_MOUNT_ENTRY **all)
{
 int n = (int)WPE_PLATFORM_MOUNT_ENTRIES(NULL, 0);

 if (n <= 0)
  return(-1);
 n += SEEN_LIST_SPARE;
 *all = calloc((size_t)n, sizeof **all);
 if (*all == NULL)
  return(-1);
 n = (int)WPE_PLATFORM_MOUNT_ENTRIES(*all, (long)((size_t)n * sizeof **all));
 if (n < 0)
  free(*all);
 return(n);
}

/** seen_mounts_each - Hand every mount of the table to @each.  Return: -1 when it cannot be read. */
static int seen_mounts_each(SeenMountEach each, void *data)
{
 WPE_PLATFORM_MOUNT_ENTRY *all;
 SeenMount m;
 int i, n = seen_list_read(&all);

 if (n < 0)
  return(-1);
 for (i = 0; i < n; i++)
 {
  m.point = all[i].f_mntonname;
  m.kind = all[i].f_fstypename;
  m.number = seen_list_number(&all[i]);
  (*each)(&m, data);
 }
 free(all);
 return(0);
}

#else

/** seen_table_each - Hand every mount written in @table to @each. */
static void seen_table_each(FILE *table, SeenMountEach each, void *data)
{
 struct mntent entry;
 char line[SEEN_MOUNT_LINE];
 SeenMount m;

 while (getmntent_r(table, &entry, line, (int)sizeof line) != NULL)
 {
  m.point = entry.mnt_dir;
  m.kind = entry.mnt_type;
  m.number = 0;
  (*each)(&m, data);
 }
}

/** seen_mounts_each - Hand every mount of the table to @each.  Return: -1 when it cannot be read. */
static int seen_mounts_each(SeenMountEach each, void *data)
{
 FILE *table = setmntent(WPE_PLATFORM_MOUNT_TABLE_NAME, "re");

 if (table == NULL)
  return(-1);
 seen_table_each(table, each, data);
 endmntent(table);
 return(0);
}

#endif

/** What a caller of wpe_seen_mounts asked to be handed the mount points. */
typedef struct
{
 void (*each)(const char *point, void *data);
 void *data;
} SeenPointAsk;

/** seen_hand_point - Hand the mount point alone to the caller's function. */
static void seen_hand_point(const SeenMount *m, void *data)
{
 SeenPointAsk *a = data;

 (*a->each)(m->point, a->data);
}

/** What is known of the mount at one place. */
typedef struct
{
 const char *point;
 int local;
} SeenAtPoint;

/** seen_note_point - Note the kind of @m when it stands at the place asked about. */
static void seen_note_point(const SeenMount *m, void *data)
{
 SeenAtPoint *a = data;

 if (strcmp(m->point, a->point) == 0)
  a->local = seen_kind_is_local(m->kind);      /* of two at one place the later one is on top */
}
#endif

void wpe_seen_mounts(void (*each)(const char *point, void *data), void *data)
{
#if WPE_PLATFORM_MOUNT_TABLE
 SeenPointAsk a;

 a.each = each;
 a.data = data;
 (void)seen_mounts_each(seen_hand_point, &a);
#else
 (void)each; (void)data;
#endif
}

int wpe_seen_table_tells_local(FILE *table, const char *point)
{
#if WPE_PLATFORM_MOUNT_TABLE && !WPE_PLATFORM_MOUNT_LIST
 SeenAtPoint a;

 a.point = point;
 a.local = 0;
 seen_table_each(table, seen_note_point, &a);
 return(a.local);
#else
 (void)table; (void)point;
 return(0);
#endif
}

int wpe_seen_mount_is_local(const char *point)
{
#if WPE_PLATFORM_MOUNT_TABLE
 SeenAtPoint a;

 a.point = point;
 a.local = 0;
 (void)seen_mounts_each(seen_note_point, &a);
 return(a.local);
#else
 (void)point;
 return(0);
#endif
}

#if WPE_PLATFORM_MOUNT_TABLE
/** The mount that holds a real path: the one with the longest mount point over it. */
typedef struct
{
 const char *path;
 size_t deepest;
 int local;
 long number;
} SeenHolding;

/** seen_note_holding - Keep @m when it holds the path more closely than those before. */
static void seen_note_holding(const SeenMount *m, void *data)
{
 SeenHolding *h = data;

 if (!seen_lies_below(h->path, m->point) || strlen(m->point) < h->deepest)
  return;
 h->deepest = strlen(m->point);           /* of two at one place the later one is on top */
 h->local = seen_kind_is_local(m->kind);
 h->number = m->number;
}

/** seen_holding - The mount that holds the real path @path, out of the table alone. */
static SeenHolding seen_holding(const char *path)
{
 SeenHolding h;

 h.path = path;
 h.deepest = 0;
 h.local = 0;
 h.number = 0;
 (void)seen_mounts_each(seen_note_holding, &h);
 return(h);
}
#endif

#if WPE_PLATFORM_MOUNT_LIST

#define SEEN_NOT_A_MOUNT   0
#define SEEN_MOUNT_LOCAL   1
#define SEEN_MOUNT_ASKED   2

/** seen_point_is - Is the mount point @point the name @rest of the folder @folder?
 * @folder: whole and without a slash at its end, "" for the root; @rest: "" for the folder itself. */
static int seen_point_is(const char *point, const char *folder, const char *rest)
{
 size_t len = strlen(folder);

 if (len == 0 && rest[0] == '\0')
  return(strcmp(point, "/") == 0);
 if (strncmp(point, folder, len) != 0)
  return(0);
 if (rest[0] == '\0')
  return(point[len] == '\0');
 return(point[len] == '/' && strcmp(point + len + 1, rest) == 0);
}

/** seen_list_at - The top mount at the whole name @name among @n of @all, or -1. */
static int seen_list_at(const WPE_PLATFORM_MOUNT_ENTRY *all, int n, const char *name)
{
 while (--n >= 0 && strcmp(all[n].f_mntonname, name) != 0)
  ;
 return(n);
}

/** seen_list_kind_holds - Is the mount of @all that holds the real path @path of this machine's kinds? */
static int seen_list_kind_holds(const WPE_PLATFORM_MOUNT_ENTRY *all, int n, const char *path)
{
 size_t deepest = 0;
 int i, local = 0;

 for (i = 0; i < n; i++)
  if (seen_lies_below(path, all[i].f_mntonname) && strlen(all[i].f_mntonname) >= deepest)
  {
   deepest = strlen(all[i].f_mntonname);
   local = seen_kind_is_local(all[i].f_fstypename);
  }
 return(local);
}

/** The folder a looked at name stands in: what names it, and what the system says it is. */
typedef struct
{
 int dirfd;
 char lead[WPE_PATH_SIZE];    /* the name's part before its last one; "" for the folder @dirfd itself */
 const char *last;
} SeenBeside;

/** seen_beside_take - Split @leaf of @dirfd.  Return: 0 when it has no last name of its own. */
static int seen_beside_take(SeenBeside *b, int dirfd, const char *leaf)
{
 const char *slash = strrchr(leaf, '/');
 size_t len = slash == NULL ? 0 : (slash == leaf ? 1 : (size_t)(slash - leaf));

 b->dirfd = dirfd;
 b->last = slash == NULL ? leaf : slash + 1;
 if (len >= sizeof b->lead || b->last[0] == '\0' || strcmp(b->last, ".") == 0 || strcmp(b->last, "..") == 0)
  return(0);
 memcpy(b->lead, leaf, len);
 b->lead[len] = '\0';
 return(1);
}

/** seen_beside_may_look - Can the folder the name stands in be looked at without asking a silent mount?
 *
 * Its way is followed name by name, links too, and no name on another machine's mount is touched.  Below an
 * open folder there is no way to follow: the caller reads in that folder already. */
static int seen_beside_may_look(const SeenBeside *b)
{
 char here[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];

 if (b->lead[0] == '/')
  return(wpe_seen_path_is_local(b->lead));
 if (b->dirfd != AT_FDCWD || b->lead[0] == '\0')
  return(1);
 return(getcwd(here, sizeof here) != NULL && WPE_FMT_WHOLE(whole, "%s/%s", here, b->lead) == WPE_FMT_OK &&
        wpe_seen_path_is_local(whole));
}

/** seen_beside_folder - Is the folder named @parent the one the name stands in? */
static int seen_beside_folder(const SeenBeside *b, const char *parent)
{
 struct stat there, here;
 int rc;

 if (!seen_beside_may_look(b) || stat(parent, &there) != 0)
  return(0);
 if (b->lead[0] != '\0')
  rc = fstatat(b->dirfd, b->lead, &here, 0);
 else
  rc = b->dirfd == AT_FDCWD ? stat(".", &here) : fstat(b->dirfd, &here);
 return(rc == 0 && here.st_dev == there.st_dev && here.st_ino == there.st_ino);
}

/** seen_list_beside - The mount that is @leaf of @dirfd, found by its folder, or -1.
 *
 * For a name that is not written as the table writes it: an open folder and an
 * entry, or a way through a link.  Both folders that are compared lie on this
 * machine's own mounts, so no silent mount is asked. */
static int seen_list_beside(const WPE_PLATFORM_MOUNT_ENTRY *all, int n, int dirfd, const char *leaf)
{
 SeenBeside b;
 char parent[WPE_PATH_SIZE];
 const char *point, *slash;
 size_t len;
 int i;

 if (!seen_beside_take(&b, dirfd, leaf))
  return(-1);
 for (i = n - 1; i >= 0; i--)
 {
  point = all[i].f_mntonname;
  slash = strrchr(point, '/');
  if (slash == NULL || strcmp(slash + 1, b.last) != 0)
   continue;
  len = slash == point ? 1 : (size_t)(slash - point);
  if (len >= sizeof parent)
   continue;
  memcpy(parent, point, len);
  parent[len] = '\0';
  if (seen_list_kind_holds(all, n, parent) && seen_beside_folder(&b, parent))
   return(i);
 }
 return(-1);
}

/** seen_list_named - The mount at @leaf of @dirfd when its whole name is known without a look, or -1. */
static int seen_list_named(const WPE_PLATFORM_MOUNT_ENTRY *all, int n, int dirfd, const char *leaf)
{
 char here[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];

 if (leaf[0] == '/')
  return(seen_list_at(all, n, leaf));
 if (dirfd != AT_FDCWD || getcwd(here, sizeof here) == NULL || WPE_FMT_WHOLE(whole, "%s/%s", here, leaf) != WPE_FMT_OK)
  return(-1);
 return(seen_list_at(all, n, whole));
}

/** seen_list_tells - What @leaf of @dirfd is by the @n mounts of @all. */
static int seen_list_tells(const WPE_PLATFORM_MOUNT_ENTRY *all, int n, int dirfd, const char *leaf)
{
 int at = seen_list_named(all, n, dirfd, leaf);

 if (at < 0)
  at = seen_list_beside(all, n, dirfd, leaf);
 if (at < 0)
  return(SEEN_NOT_A_MOUNT);
 return(seen_kind_is_local(all[at].f_fstypename) ? SEEN_MOUNT_LOCAL : SEEN_MOUNT_ASKED);
}

/** seen_listed_mount - What @leaf of @dirfd is, by the table as it is now. */
static int seen_listed_mount(int dirfd, const char *leaf)
{
 WPE_PLATFORM_MOUNT_ENTRY *all;
 int told, n = seen_list_read(&all);

 if (n < 0)
  return(SEEN_NOT_A_MOUNT);
 told = seen_list_tells(all, n, dirfd, leaf);
 free(all);
 return(told);
}

/** seen_listing_mount - seen_listed_mount for the entries of a list: thousands of them share one
 * read of the table, which is read again after SEEN_LIST_KEPT_S seconds. */
static int seen_listing_mount(int dirfd, const char *leaf)
{
 static WPE_PLATFORM_MOUNT_ENTRY *all;
 static int n = -1;
 static time_t read_at;
 struct timespec now;

 (void)clock_gettime(CLOCK_MONOTONIC, &now);
 if (n < 0 || now.tv_sec - read_at > SEEN_LIST_KEPT_S)
 {
  if (n >= 0)
   free(all);
  n = seen_list_read(&all);
  read_at = now.tv_sec;
 }
 if (n < 0)
  return(SEEN_NOT_A_MOUNT);
 return(seen_list_tells(all, n, dirfd, leaf));
}

/** seen_fill_mount - Record a mount point nobody asked: a folder, and nothing more is known of it. */
static void seen_fill_mount(WpeSeen *s)
{
 wpe_seen_forget(s);
 s->known = 1;
 s->seen_kind = S_IFDIR;
}

/* The table a walking child took with it: no memory is asked for after a fork. */
static WPE_PLATFORM_MOUNT_ENTRY seen_taken[SEEN_TAKEN_MOST];
static int seen_taken_n;
#endif

void wpe_seen_mounts_take(void)
{
#if WPE_PLATFORM_MOUNT_LIST
 int n = (int)WPE_PLATFORM_MOUNT_ENTRIES(seen_taken, (long)sizeof seen_taken);

 seen_taken_n = n > 0 ? n : 0;
#endif
}

unsigned long long wpe_seen_taken_mount(const char *folder, const char *rest)
{
#if WPE_PLATFORM_MOUNT_LIST
 const char *at;
 unsigned long long name = 1469598103934665603ULL;     /* FNV-1a of the mount point: the same in every child */
 int i = seen_taken_n;

 while (--i >= 0 && !seen_point_is(seen_taken[i].f_mntonname, folder, rest))
  ;
 if (i < 0)
  return(0);
 for (at = seen_taken[i].f_mntonname; *at != '\0'; at++)
  name = (name ^ (unsigned char)*at) * 1099511628211ULL;
 return(name != 0 ? name : 1);
#else
 (void)folder; (void)rest;
 return(0);
#endif
}

int wpe_seen_look_listed(int dirfd, const char *leaf, int follow, WpeSeen *s)
{
#if WPE_PLATFORM_MOUNT_LIST
 if (seen_listing_mount(dirfd, leaf) == SEEN_MOUNT_ASKED)
 {
  seen_fill_mount(s);
  return(0);
 }
#elif WPE_SEEN_USE_STATX
 if (seen_statx_mount(dirfd, leaf, follow ? 0 : AT_SYMLINK_NOFOLLOW, s))
  return(0);
#endif
 return(wpe_seen_look_at(dirfd, leaf, follow, s));
}

#if WPE_PLATFORM_MOUNT_TABLE && !WPE_PLATFORM_MOUNT_LIST
#define SEEN_MOUNT_POINT_WORD 4   /* the words before the mount point in a line with numbers */

/** seen_octal - Is @c a digit of the table's octal escapes? */
static int seen_octal(char c)
{
 return(c >= '0' && c <= '7');
}

/** seen_mount_word_plain - Turn the table's \040 for a blank and its like back, in place. */
static void seen_mount_word_plain(char *word)
{
 char *to = word;

 while (*word != '\0')
 {
  if (word[0] == '\\' && seen_octal(word[1]) && seen_octal(word[2]) && seen_octal(word[3]))
  {
   *to++ = (char)((word[1] - '0') * 64 + (word[2] - '0') * 8 + (word[3] - '0'));
   word += 4;
  }
  else
   *to++ = *word++;
 }
 *to = '\0';
}

/** seen_mount_line_point - The mount point in @line of the table with numbers, or NULL. */
static char *seen_mount_line_point(char *line)
{
 char *rest = NULL, *word = strtok_r(line, " ", &rest);
 int i;

 for (i = 0; i < SEEN_MOUNT_POINT_WORD && word != NULL; i++)
  word = strtok_r(NULL, " ", &rest);
 if (word != NULL)
  seen_mount_word_plain(word);
 return(word);
}
#endif

long wpe_seen_mount_number(const char *path)
{
#if WPE_PLATFORM_MOUNT_LIST
 return(seen_holding(path).number);
#elif WPE_PLATFORM_MOUNT_TABLE
 FILE *table = fopen(WPE_PLATFORM_MOUNT_NUMBERS_NAME, "re");
 char line[SEEN_MOUNT_LINE];
 const char *point;
 size_t deepest = 0;
 long number, found = 0;
 int whole = 1, starts;

 if (table == NULL)
  return(0);
 while (fgets(line, (int)sizeof line, table) != NULL)
 {
  starts = whole;
  whole = (strchr(line, '\n') != NULL);     /* a longer line comes in pieces: the first has the name */
  if (!starts)
   continue;
  number = strtol(line, NULL, 10);
  point = seen_mount_line_point(line);
  if (point == NULL || !seen_lies_below(path, point) || strlen(point) < deepest)
   continue;
  deepest = strlen(point);                  /* of two at one place the later one is on top */
  found = number;
 }
 fclose(table);
 return(found);
#else
 (void)path;
 return(0);
#endif
}

#if WPE_PLATFORM_MOUNT_TABLE
#define SEEN_LINKS_MOST 40   /* the links the kernel follows in one name */

/** seen_holding_mount_is_local - The kind of the mount that holds the real path @path, out of the table alone. */
static int seen_holding_mount_is_local(const char *path)
{
 return(seen_holding(path).local);
}

/** A name being resolved: the part that is real, the part not looked at yet, and the links met. */
typedef struct
{
 char done[WPE_PATH_SIZE];    /* "" for the root */
 char rest[WPE_PATH_SIZE];
 int  links;
} SeenWalk;

/** seen_walk_up - ".." after the real part: its last name goes. */
static void seen_walk_up(SeenWalk *w)
{
 char *slash = strrchr(w->done, '/');

 if (slash != NULL)
  *slash = '\0';
}

/** seen_walk_take - Take the first name off the part not looked at.  @name: receives it, "" at a slash. */
static void seen_walk_take(SeenWalk *w, char *name)
{
 size_t len = strcspn(w->rest, "/");
 size_t past = len + (w->rest[len] == '/');

 memcpy(name, w->rest, len);
 name[len] = '\0';
 memmove(w->rest, w->rest + past, strlen(w->rest + past) + 1);
}

/** seen_walk_follow - The name @at is a link: its target stands before what is left.  0, or -1 when not. */
static int seen_walk_follow(SeenWalk *w, const char *at)
{
 char target[WPE_PATH_SIZE], joined[WPE_PATH_SIZE];
 ssize_t got = readlink(at, target, sizeof target - 1);

 if (got <= 0 || (size_t)got >= sizeof target - 1 || ++w->links > SEEN_LINKS_MOST)
  return(-1);
 target[got] = '\0';
 if (WPE_FMT_WHOLE(joined, "%s/%s", target, w->rest) != WPE_FMT_OK)
  return(-1);
 memcpy(w->rest, joined, strlen(joined) + 1);
 if (target[0] == '/')
  w->done[0] = '\0';
 return(0);
}

/**
 * seen_walk_step - Look at the next name of the walk, if its mount is one of this machine's.
 * Return: 1 to go on, or the answer: -1 for a name on another mount or one that cannot be resolved.
 */
static int seen_walk_step(SeenWalk *w)
{
 char name[WPE_PATH_SIZE], at[WPE_PATH_SIZE], far[WPE_PATH_SIZE];
 struct stat st;

 seen_walk_take(w, name);
 if (name[0] == '\0' || strcmp(name, ".") == 0)
  return(1);
 if (strcmp(name, "..") == 0)
 {
  seen_walk_up(w);
  return(1);
 }
 if (WPE_FMT_WHOLE(at, "%s/%s", w->done, name) != WPE_FMT_OK)
  return(-1);
 if (!seen_holding_mount_is_local(at))
 {
  /* Not looked at, nor anything below it; a mount of ours may still lie deeper. */
  if (WPE_FMT_WHOLE(far, "%s/%s", at, w->rest) != WPE_FMT_OK || !seen_holding_mount_is_local(far))
   return(-1);
  memcpy(w->done, at, strlen(at) + 1);
  return(1);
 }
 if (lstat(at, &st) == 0 && S_ISLNK(st.st_mode))
  return(seen_walk_follow(w, at) == 0 ? 1 : -1);
 memcpy(w->done, at, strlen(at) + 1);
 return(1);
}
#endif

int wpe_seen_path_is_local(const char *path)
{
#if WPE_PLATFORM_MOUNT_TABLE
 SeenWalk w;

 w.done[0] = '\0';
 w.links = 0;
 if (path[0] != '/' || WPE_FMT_WHOLE(w.rest, "%s", path) != WPE_FMT_OK)
  return(0);
 while (w.rest[0] != '\0')
  if (seen_walk_step(&w) < 0)
   return(0);
 return(seen_holding_mount_is_local(w.done[0] != '\0' ? w.done : "/"));
#else
 (void)path;
 return(1);
#endif
}

int wpe_seen_is_mount_point(int dirfd, const char *leaf)
{
#if WPE_PLATFORM_MOUNT_LIST
 return(seen_listed_mount(dirfd, leaf) != SEEN_NOT_A_MOUNT);
#elif WPE_SEEN_USE_STATX
 WpeSeen s;

 return(seen_statx_mount(dirfd, leaf, AT_SYMLINK_NOFOLLOW, &s));
#else
 (void)dirfd; (void)leaf;
 return(0);
#endif
}

/**
 * wpe_seen_look_name - Record what a path names.
 * @follow: 1 to look at what a final link leads to, 0 at the name itself.
 *
 * Return: 0, or -1 with errno set and @s forgotten.
 */
int wpe_seen_look_name(const char *path, int follow, WpeSeen *s)
{
 return(wpe_seen_look_at(AT_FDCWD, path, follow, s));
}

/**
 * seen_read_link_text - Keep a link's whole target text in the record.
 *
 * The text counts only when it fitted and its length is the size the look
 * reported: a link swapped for another between the two calls leaves
 * has_text at 0 and the judge falls to the stamps.
 */
static void seen_read_link_text(const char *path, WpeSeenName *n)
{
 ssize_t got = readlink(path, n->text, sizeof n->text - 1);

 if (got < 0 || (size_t)got >= sizeof n->text - 1)
  return;
 if ((off_t)got != n->seen.seen_size)
  return;
 n->text[got] = '\0';
 n->len = (size_t)got;
 n->has_text = 1;
}

/**
 * wpe_seen_name_look - Record a name itself, with the text of a link.
 *
 * Used where the sentence must say "a link took the name" and the same link
 * made again must not look like another one.  A failed look leaves the
 * record unknown.
 */
void wpe_seen_name_look(const char *path, WpeSeenName *n)
{
 n->has_text = 0;
 n->len = 0;
 n->text[0] = '\0';
 if (wpe_seen_look_name(path, 0, &n->seen) != 0)
  return;
 if (n->seen.seen_kind == S_IFLNK)
  seen_read_link_text(path, n);
}

/* ---- the judge ------------------------------------------------------ */

/** Do two times fall on the same tick? */
static int seen_time_equal(const struct timespec *a, const struct timespec *b)
{
 return(a->tv_sec == b->tv_sec && a->tv_nsec == b->tv_nsec);
}

/** Do the records name the same device, inode and kind of object? */
static int seen_same_number(const WpeSeen *a, const WpeSeen *b)
{
 return(a->seen_dev == b->seen_dev && a->seen_ino == b->seen_ino && a->seen_kind == b->seen_kind);
}

/** Do both records have a birth time, and is it one? */
static int seen_births_comparable(const WpeSeen *a, const WpeSeen *b)
{
 return(a->seen_has_birth && b->seen_has_birth);
}

/** Is the first time later than the second? */
static int seen_time_later(const struct timespec *a, const struct timespec *b)
{
 if (a->tv_sec != b->tv_sec)
  return(a->tv_sec > b->tv_sec);
 return(a->tv_nsec > b->tv_nsec);
}

/**
 * wpe_seen_changed_by_then - Was an object last changed no later than another one?  (we_seen.h)
 *
 * The change time moves with every write, whichever name or open descriptor it goes through, and no program can set
 * it back.  The same moment counts: a command writes a file and closes its folder within one tick of the clock.
 */
int wpe_seen_changed_by_then(const WpeSeen *s, const WpeSeen *mark)
{
 return(wpe_seen_known(s) && wpe_seen_known(mark) && !seen_time_later(&s->seen_ctime, &mark->seen_ctime));
}

/* The local file systems of Linux, f_type of statfs: the kernel alone sets a change time on them, by this machine's
   clock.  Should one not move it at a rename, a file the run moved reads as changed outside the run and is left to
   him, never taken back. */
#define SEEN_FS_EXT   0xEF53UL
#define SEEN_FS_TMPFS 0x01021994UL
#define SEEN_FS_BTRFS 0x9123683EUL
#define SEEN_FS_XFS   0x58465342UL

/** wpe_seen_fs_stamps_here - May change times of this kind of file system be compared with this machine's clock?
    (we_seen.h) */
int wpe_seen_fs_stamps_here(unsigned long type)
{
 return(type == SEEN_FS_EXT || type == SEEN_FS_TMPFS || type == SEEN_FS_BTRFS || type == SEEN_FS_XFS);
}

/*
 * The local file systems of the systems that give a name.  On each the kernel alone sets the change time, by this
 * machine's clock, moves it at a write, a rename, a chmod and a link, and stamps finely enough that what a command
 * writes right after its beginning reads as written after it.  OpenBSD stamps behind the clock a program can read, and
 * wpe_seen_moment_now allows for it.  Not here: hfs keeps whole seconds, so a command that ends within the second it
 * began in would not be dated.
 */
typedef struct {
 int         os;               /* WPE_PLATFORM_SYSTEM_* */
 const char *name;             /* f_fstypename */
} SeenNamedFs;

static const SeenNamedFs SEEN_DATED_BY_NAME[] = {
 { WPE_PLATFORM_SYSTEM_MACOS,   "apfs"  },
 { WPE_PLATFORM_SYSTEM_FREEBSD, "ufs"   },
 { WPE_PLATFORM_SYSTEM_FREEBSD, "zfs"   },
 { WPE_PLATFORM_SYSTEM_FREEBSD, "tmpfs" },
 { WPE_PLATFORM_SYSTEM_NETBSD,  "ffs"   },
 { WPE_PLATFORM_SYSTEM_NETBSD,  "tmpfs" },
 { WPE_PLATFORM_SYSTEM_OPENBSD, "ffs"   }
};

/** wpe_seen_named_fs_stamps_here - May change times of the file system of this name, on this system, be compared with
    the machine's clock?  (we_seen.h) */
int wpe_seen_named_fs_stamps_here(int os, const char *name)
{
 size_t i;

 for (i = 0; i < sizeof SEEN_DATED_BY_NAME / sizeof SEEN_DATED_BY_NAME[0]; i++)
  if (SEEN_DATED_BY_NAME[i].os == os && strcmp(SEEN_DATED_BY_NAME[i].name, name) == 0) return(1);
 return(0);
}

/**
 * wpe_seen_disk_stamps_here - May a change time of a file there be compared with a moment of this machine?  (we_seen.h)
 *
 * What the user gets: his edits are told from the assistant's on the usual disks of his system.  A network folder
 * has its server's clock, and gets no answer from a date.
 */
int wpe_seen_disk_stamps_here(const char *path)
{
#if WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_F_TYPE
 struct statfs fs;

 if (statfs(path, &fs) != 0) return(0);
 return(wpe_seen_fs_stamps_here((unsigned long)fs.f_type));
#elif WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_FSTYPENAME
 struct statfs fs;

 if (statfs(path, &fs) != 0) return(0);
 return(wpe_seen_named_fs_stamps_here(WPE_PLATFORM_SYSTEM, fs.f_fstypename));
#elif WPE_PLATFORM_STATFS_KIND == WPE_PLATFORM_STATFS_STATVFS
 struct statvfs fs;

 if (statvfs(path, &fs) != 0) return(0);
 return(wpe_seen_named_fs_stamps_here(WPE_PLATFORM_SYSTEM, fs.f_fstypename));
#else
 (void)path;
 return(0);
#endif
}

/** wpe_seen_changed_no_later - Was an object last changed by a moment?  (we_seen.h) */
int wpe_seen_changed_no_later(const WpeSeen *s, const WpeSeenMoment *m)
{
 if (!wpe_seen_known(s)) return(0);
 if (s->seen_ctime.tv_nsec == 0) return(s->seen_ctime.tv_sec < m->moment_at.tv_sec);
 return(!seen_time_later(&s->seen_ctime, &m->moment_at));
}

/** wpe_seen_changed_within - Was an object last changed between two moments?  (we_seen.h) */
int wpe_seen_changed_within(const WpeSeen *s, const WpeSeenMoment *from, const WpeSeenMoment *to)
{
 if (!wpe_seen_changed_no_later(s, to)) return(0);
 if (s->seen_ctime.tv_nsec == 0) return(s->seen_ctime.tv_sec > from->moment_at.tv_sec);
 return(!seen_time_later(&from->moment_at, &s->seen_ctime));
}

/** wpe_seen_text_within - Is the text stamped between two moments?  (we_seen.h) */
int wpe_seen_text_within(const WpeSeen *s, const WpeSeenMoment *from, const WpeSeenMoment *to)
{
 if (!wpe_seen_known(s)) return(0);
 if (s->seen_mtime.tv_nsec == 0)
  return(s->seen_mtime.tv_sec > from->moment_at.tv_sec && s->seen_mtime.tv_sec < to->moment_at.tv_sec);
 return(!seen_time_later(&from->moment_at, &s->seen_mtime) && !seen_time_later(&s->seen_mtime, &to->moment_at));
}

/**
 * wpe_seen_moment_now - Take the present moment.  @m: receives it.
 *
 * The kernel stamps an object with a clock that stands still between two ticks; the fine clock is ahead of it, and a
 * file made just after the moment would look older than it.  So the coarse one is asked where there is one, and where
 * there is none the moment is taken back by what the stamps can stand behind.
 */
void wpe_seen_moment_now(WpeSeenMoment *m)
{
#ifdef CLOCK_REALTIME_COARSE
 if (clock_gettime(CLOCK_REALTIME_COARSE, &m->moment_at) == 0) return;
#endif
 if (clock_gettime(CLOCK_REALTIME, &m->moment_at) == 0) wpe_seen_moment_back(m, WPE_PLATFORM_STAMPS_BEHIND_MS);
 else memset(m, 0, sizeof *m);
}

#define SEEN_MS_PER_S  1000L
#define SEEN_NS_PER_MS 1000000L

/** wpe_seen_moment_back - The moment @ms milliseconds before it.  (we_seen.h) */
void wpe_seen_moment_back(WpeSeenMoment *m, long ms)
{
 long ns = m->moment_at.tv_nsec - ms % SEEN_MS_PER_S * SEEN_NS_PER_MS;

 m->moment_at.tv_sec -= ms / SEEN_MS_PER_S + (ns < 0);
 m->moment_at.tv_nsec = ns < 0 ? ns + SEEN_MS_PER_S * SEEN_NS_PER_MS : ns;
}

void wpe_seen_moment_of_birth(WpeSeenMoment *m, const WpeSeen *s)
{
 memset(m, 0, sizeof *m);
 if (wpe_seen_known(s) && s->seen_has_birth) m->moment_at = s->seen_birth;
}

/** wpe_seen_moment_known - Is this a moment, or the one that nothing was made before?  (we_seen.h) */
int wpe_seen_moment_known(const WpeSeenMoment *m)
{
 return(m->moment_at.tv_sec != 0 || m->moment_at.tv_nsec != 0);
}

/** seen_stamp_before - Does a stamp lie before a moment?  A stamp in whole seconds is compared in whole seconds. */
static int seen_stamp_before(const struct timespec *stamp, const WpeSeenMoment *m)
{
 if (stamp->tv_nsec == 0) return(stamp->tv_sec < m->moment_at.tv_sec);
 return(seen_time_later(&m->moment_at, stamp));
}

/** wpe_seen_birth_told - Does the system say when this object was made?  (we_seen.h) */
int wpe_seen_birth_told(const WpeSeen *s)
{
 return(wpe_seen_known(s) && s->seen_has_birth && s->seen_birth_trust == WPE_SEEN_BIRTH_KERNEL);
}

/** wpe_seen_made_before - Is an object older than a moment? (we_seen.h) */
int wpe_seen_made_before(const WpeSeen *s, const WpeSeenMoment *m)
{
 return(wpe_seen_birth_told(s) && seen_stamp_before(&s->seen_birth, m));
}

/**
 * wpe_seen_birth_lies_before - Is the birth time an object has earlier than a moment?  (we_seen.h)
 *
 * What the user gets: a file of his that a command moved is not taken for the command's own because the system lets
 * its owner set the date it was made on.
 */
int wpe_seen_birth_lies_before(const WpeSeen *s, const WpeSeenMoment *m)
{
 return(wpe_seen_known(s) && wpe_seen_moment_known(m) && s->seen_has_birth && seen_stamp_before(&s->seen_birth, m));
}

/**
 * wpe_seen_text_lies_before - Was the text of an object last written before a moment, by its own date?  (we_seen.h)
 *
 * What the user gets: a move from another disk makes a new file, with a new birth on every system, and keeps the date
 * of the text.  A date in whole seconds that falls into the second of the moment can be from before it, and counts.
 */
int wpe_seen_text_lies_before(const WpeSeen *s, const WpeSeenMoment *m)
{
 if (!wpe_seen_known(s) || !wpe_seen_moment_known(m)) return(0);
 if (s->seen_mtime.tv_nsec == 0) return(s->seen_mtime.tv_sec <= m->moment_at.tv_sec);
 return(seen_stamp_before(&s->seen_mtime, m));
}

/** wpe_seen_text_time - The date of the text, whole (we_seen.h). */
void wpe_seen_text_time(const WpeSeen *s, struct timespec *at)
{
 *at = s->seen_mtime;
}

/** Can the birth time of these two looks only have gone back between them? */
static int seen_birth_went_back_only(const WpeSeen *a, const WpeSeen *b)
{
 return(a->seen_birth_trust == WPE_SEEN_BIRTH_BACK_ONLY && b->seen_birth_trust == WPE_SEEN_BIRTH_BACK_ONLY);
}

/** Do the owner, group, mode, size and modification time agree? */
static int seen_fields_agree(const WpeSeen *a, const WpeSeen *b)
{
 return(a->seen_uid == b->seen_uid && a->seen_gid == b->seen_gid &&
        a->seen_mode == b->seen_mode && a->seen_size == b->seen_size &&
        seen_time_equal(&a->seen_mtime, &b->seen_mtime));
}

/**
 * seen_judge_same_stamp - The answer when the status-change times are equal.
 *
 * Nothing touched the object, or something made another one inside the same
 * tick of the file system's clock.  A newcomer in that tick must also have
 * the same owner, group, mode, size and modification time, and only that
 * owner or root can make it: a file of another user fails on the owner.  When
 * both records have a birth time the births must agree too.
 */
static WpeSeenIs seen_judge_same_stamp(const WpeSeen *then, const WpeSeen *now)
{
 if (!seen_fields_agree(then, now))
  return(WPE_SEEN_UNSURE);
 if (seen_births_comparable(then, now) && !seen_time_equal(&then->seen_birth, &now->seen_birth))
  return(WPE_SEEN_UNSURE);
 return(WPE_SEEN_SAME);
}

/**
 * seen_judge_touched - The answer when the object was changed after the look.
 *
 * With a birth time on both sides the same birth and the same owner is the
 * same object touched since.  A different birth is another object where only
 * the kernel sets it (statx) and not proven where its owner can set it
 * (FreeBSD, NetBSD, macOS).  Without a usable birth nothing can tell a
 * touched file from a new one, which is UNSURE: the user gets a question,
 * never a silent write.
 */
static WpeSeenIs seen_judge_touched(const WpeSeen *then, const WpeSeen *now)
{
 if (!seen_births_comparable(then, now))
  return(WPE_SEEN_UNSURE);
 if (seen_time_equal(&then->seen_birth, &now->seen_birth))
 {
  if (then->seen_uid == now->seen_uid)
   return(WPE_SEEN_SAME);
  return(WPE_SEEN_UNSURE);
 }
 if (then->seen_birth_trust != WPE_SEEN_BIRTH_KERNEL || now->seen_birth_trust != WPE_SEEN_BIRTH_KERNEL)
  return(WPE_SEEN_UNSURE);
 return(WPE_SEEN_OTHER);
}

/**
 * wpe_seen_judge - Is the object now the one that was seen?
 * @then: what the editor remembered.  @now: a look made just now.
 *
 * Lets Save write into the file the window read, and ask the user instead
 * when another file, or one that cannot be told from it, took the name.  A
 * record that is not known on either side is UNSURE, never SAME.
 */
WpeSeenIs wpe_seen_judge(const WpeSeen *then, const WpeSeen *now)
{
 if (!then->known || !now->known)
  return(WPE_SEEN_UNSURE);
 if (!seen_same_number(then, now))
  return(WPE_SEEN_OTHER);
 if (seen_time_equal(&then->seen_ctime, &now->seen_ctime))
  return(seen_judge_same_stamp(then, now));
 return(seen_judge_touched(then, now));
}

/**
 * wpe_seen_judge_untouched - Is the object the one seen, and not written since?
 * @then: what the editor remembered.  @now: a look made just now.
 *
 * What the user gets: a program the editor pinned (the git it runs for the
 * review) is not trusted after a command rewrote it in place.  The judge
 * answers SAME for a touched file with the same birth; this one also needs
 * the same status-change time and the same size.
 * Return: SAME only when nothing about the object changed.
 */
WpeSeenIs wpe_seen_judge_untouched(const WpeSeen *then, const WpeSeen *now)
{
 if (!then->known || !now->known)
  return(WPE_SEEN_UNSURE);
 if (!seen_same_number(then, now))
  return(WPE_SEEN_OTHER);
 if (!seen_time_equal(&then->seen_ctime, &now->seen_ctime) || then->seen_size != now->seen_size)
  return(WPE_SEEN_UNSURE);
 return(wpe_seen_judge(then, now));
}

/**
 * wpe_seen_judge_proved - Is the object proven to be the one that was seen?
 * @then: what the editor remembered.  @now: a look made just now.
 *
 * What the user gets: an answer a number the file system gave back cannot
 * fake.  wpe_seen_judge also answers SAME when nothing it can see differs (one
 * device, number and kind, one status-change time, and one owner, group, mode,
 * size and modification time).  That is the right answer for a file nobody
 * touched, and a guess where a removed object's number came straight back to a
 * new one: a system that keeps no birth time gives both files the same stamp
 * when it makes them close together (measured on OpenBSD 8.0, where one ffs
 * timestamp covered a removal and the eleven files made after it).  Only a
 * birth time both looks carry proves the object, so this answers UNSURE for
 * that guess and leaves every other answer as the judge gave it.  A caller
 * that acts on the object asks wpe_seen_judge; a caller that is about to say
 * that a name the user knows is answered by another name asks this.
 * Return: SAME only when the two looks are proven to be one object.
 */
WpeSeenIs wpe_seen_judge_proved(const WpeSeen *then, const WpeSeen *now)
{
 WpeSeenIs is = wpe_seen_judge(then, now);

 if (is != WPE_SEEN_SAME)
  return(is);
 if (!seen_births_comparable(then, now))
  return(WPE_SEEN_UNSURE);
 return(WPE_SEEN_SAME);
}

/**
 * wpe_seen_judge_contradicted - Is the object proven to be another one than the one seen?
 * @then: what the editor remembered.  @now: a look made just now.
 *
 * What the user gets: a file the run removed is told as removed, instead of
 * being answered by a file the run made that took its number.  Where only the
 * kernel sets the birth time, wpe_seen_judge already proves that (its last
 * step answers OTHER), so this adds the systems where the owner of a file can
 * set its birth time and can only set it back.  There a birth later than the
 * one remembered belongs to an object made after the look, which cannot be
 * the object seen, however much the rest agrees.  A birth that went back
 * proves nothing.  Where either look reads a birth its owner can move either
 * way, or one side has none, nothing is contradicted.  The rule is the system
 * calls': a server that applies a client's birth time is not held to it.  A
 * guard that acts on an object asks wpe_seen_judge; a caller that is about to
 * say a name is gone asks this.
 * Return: OTHER when the two looks are proven to be two objects, else the
 * answer wpe_seen_judge gave, unchanged.
 */
WpeSeenIs wpe_seen_judge_contradicted(const WpeSeen *then, const WpeSeen *now)
{
 WpeSeenIs is = wpe_seen_judge(then, now);

 if (is == WPE_SEEN_OTHER || !seen_births_comparable(then, now))
  return(is);
 if (!seen_birth_went_back_only(then, now))
  return(is);
 if (seen_time_later(&now->seen_birth, &then->seen_birth))
  return(WPE_SEEN_OTHER);
 return(is);
}

/**
 * seen_after_own_change_agrees - Did only the editor's own chmod differ between two looks?
 *
 * A change of mode moves the status-change time forward and the mode, and
 * nothing else: owner, group, size and modification time are the same, and
 * the time did not go back.  A file that took the number in between has
 * its own modification time (and, made by another user, its own owner).
 */
static int seen_after_own_change_agrees(const WpeSeen *before, const WpeSeen *after)
{
 if (before->seen_uid != after->seen_uid || before->seen_gid != after->seen_gid)
  return(0);
 if (before->seen_size != after->seen_size || !seen_time_equal(&before->seen_mtime, &after->seen_mtime))
  return(0);
 if (after->seen_ctime.tv_sec != before->seen_ctime.tv_sec)
  return(after->seen_ctime.tv_sec > before->seen_ctime.tv_sec);
 return(after->seen_ctime.tv_nsec >= before->seen_ctime.tv_nsec);
}

/**
 * wpe_seen_judge_after_own_change - Is the object the one the editor just changed the mode of?
 * @before: a look made just before the editor changed the object's mode;
 * @after: a look made just after.
 *
 * Lets the mode owner tell, after it changed the permissions of a file by
 * name, that the name still leads to that file, and not to a file that took
 * its number in between.  The change moved the status-change time and the
 * mode, so the plain judge can fail to say SAME.  Where both looks have a
 * birth time that judge decides (a newcomer has another birth).  Without one
 * the answer is SAME only if the owner, group, size and modification time
 * agree and the time did not go back; anything else is UNSURE, never SAME.
 * Only for two looks around one call of the editor's own: a record kept from
 * an earlier moment is judged by wpe_seen_judge.
 */
WpeSeenIs wpe_seen_judge_after_own_change(const WpeSeen *before, const WpeSeen *after)
{
 WpeSeenIs is = wpe_seen_judge(before, after);

 if (is != WPE_SEEN_UNSURE || seen_births_comparable(before, after))
  return(is);
 if (!before->known || !after->known)
  return(WPE_SEEN_UNSURE);
 if (seen_after_own_change_agrees(before, after))
  return(WPE_SEEN_SAME);
 return(WPE_SEEN_UNSURE);
}

/**
 * wpe_seen_only_lost_a_name - Did an object change in nothing but the name that was just taken from it?
 *
 * What the user gets: r takes every name a run gave one file, also where only the change time tells files apart and
 * taking the first name moved it.  The count of names had to be the remembered one and has to have dropped by the one
 * taken; bits, owner, size and text time have to be as they were.
 */
int wpe_seen_only_lost_a_name(const WpeSeen *seen, const WpeSeen *before, const WpeSeen *after, int held)
{
 if (seen->seen_nlink != before->seen_nlink || before->seen_mode != after->seen_mode)
  return(0);
 if (wpe_seen_judge_after_own_change(before, after) != WPE_SEEN_SAME)
  return(0);
 return(after->seen_nlink + 1 == before->seen_nlink || (held && after->seen_nlink == before->seen_nlink));
}

/**
 * wpe_seen_name_judge - Is the name now the link or file that was seen there?
 *
 * ONLY WORDS A SENTENCE.  The same target text at the same name can lead
 * elsewhere after a folder above it was swapped, so this never allows an
 * action.  It tells "a link took the name" from "another file took it" in the
 * message: a link whose whole target text is the same is the same link, and
 * another text is another link.  Anything else goes to wpe_seen_judge.
 */
WpeSeenIs wpe_seen_name_judge(const WpeSeenName *then, const WpeSeenName *now)
{
 if (!then->seen.known || !now->seen.known)
  return(WPE_SEEN_UNSURE);
 if (!seen_same_number(&then->seen, &now->seen))
  return(WPE_SEEN_OTHER);
 if (then->has_text && now->has_text)
 {
  if (then->len == now->len && memcmp(then->text, now->text, then->len) == 0)
   return(WPE_SEEN_SAME);
  return(WPE_SEEN_OTHER);
 }
 return(wpe_seen_judge(&then->seen, &now->seen));
}

/* ---- two looks of one moment, or a held descriptor ------------------ */

/**
 * wpe_seen_same_now - Are two stats made now one object?
 *
 * For two looks made in one call, or a name against a descriptor still open:
 * the number cannot be given back in between, so device, inode and kind are
 * enough.  Not for a record kept from an earlier moment: that is
 * wpe_seen_judge.
 */
int wpe_seen_same_now(const struct stat *a, const struct stat *b)
{
 return(a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
        (a->st_mode & S_IFMT) == (b->st_mode & S_IFMT));
}

/**
 * seen_test_hides_pipe_identity - Does the test hook ask every pipe to have no identity?
 *
 * The seam read-no-pipe-identity lets a row on Linux play NetBSD and
 * OpenBSD.  It changes what a start descriptor and the probe pipe look like
 * through wpe_seen_ident_of; a FIFO with a name on a file system keeps its
 * own device, as it does there.  A test hook only.
 */
static int seen_test_hides_pipe_identity(void)
{
 return(wpe_test_fault_count(WPE_TEST_FAULT_READ_NO_PIPE_IDENTITY) != 0);
}

/**
 * wpe_seen_ident_of - The identity a start descriptor is known by.
 * @st: its stat; @id: receives device and number.
 *
 * What the user gets: a descriptor the editor was started with is told from
 * another pipe that took its number later, wherever the system gives a pipe
 * a number.  A pipe with device 0 and number 0 has no identity (ident_known 0).
 */
void wpe_seen_ident_of(const struct stat *st, WpeSeenIdent *id)
{
 id->ident_dev = st->st_dev;
 id->ident_ino = st->st_ino;
 if (S_ISFIFO(st->st_mode) && seen_test_hides_pipe_identity())
 {
  id->ident_dev = 0;
  id->ident_ino = 0;
 }
 id->ident_known = id->ident_dev != 0 || id->ident_ino != 0;
}

/**
 * wpe_seen_ident_of_device - Keep only the device an object is on.
 * @st: its stat; @id: receives the device (the real one, never the hook's).
 *
 * Lets the load learn which device an unnamed pipe carries on this system.
 * The test hook plays a system whose pipes have device 0 only in
 * wpe_seen_ident_of, which is the identity of a start descriptor; the probe
 * keeps the real device, so a pipe made by a program is still told from a
 * FIFO with a name under the hook, as on those systems.
 */
void wpe_seen_ident_of_device(const struct stat *st, WpeSeenIdent *id)
{
 id->ident_dev = st->st_dev;
 id->ident_ino = 0;
 id->ident_known = 1;
}

/**
 * wpe_seen_ident_known - Has this identity a device or a number?
 */
int wpe_seen_ident_known(const WpeSeenIdent *id)
{
 return(id->ident_known);
}

/**
 * wpe_seen_ident_same - Are two identities taken from one descriptor the same?
 */
int wpe_seen_ident_same(const WpeSeenIdent *a, const WpeSeenIdent *b)
{
 return(a->ident_dev == b->ident_dev && a->ident_ino == b->ident_ino);
}

/**
 * wpe_seen_ident_on_device - Is an object on the device a probe found?
 * @st: its stat; @dev: an identity from wpe_seen_ident_of_device.
 */
int wpe_seen_ident_on_device(const struct stat *st, const WpeSeenIdent *dev)
{
 return(st->st_dev == dev->ident_dev);
}

/** wpe_seen_to_numbers - See we_seen.h. */
void wpe_seen_to_numbers(const WpeSeen *s, long long v[WPE_SEEN_NUMBERS])
{
 v[0] = (long long)s->seen_kind;
 v[1] = (long long)s->seen_dev;
 v[2] = (long long)s->seen_ino;
 v[3] = (long long)s->seen_uid;
 v[4] = (long long)s->seen_gid;
 v[5] = (long long)s->seen_mode;
 v[6] = (long long)s->seen_size;
 v[7] = (long long)s->seen_nlink;
 v[8] = (long long)s->seen_ctime.tv_sec;
 v[9] = (long long)s->seen_ctime.tv_nsec;
 v[10] = (long long)s->seen_mtime.tv_sec;
 v[11] = (long long)s->seen_mtime.tv_nsec;
 v[12] = (long long)s->seen_has_birth;
 v[13] = (long long)s->seen_birth_trust;
 v[14] = (long long)s->seen_birth.tv_sec;
 v[15] = (long long)s->seen_birth.tv_nsec;
}

/** seen_birth_trust_of - The trust in a birth time by its number; one that is not known is the weakest. */
static WpeSeenBirthTrust seen_birth_trust_of(long long v)
{
 if (v < WPE_SEEN_BIRTH_KERNEL || v > WPE_SEEN_BIRTH_ANY_WAY)
  return WPE_SEEN_BIRTH_ANY_WAY;
 return (WpeSeenBirthTrust)v;
}

/** wpe_seen_from_numbers - See we_seen.h. */
void wpe_seen_from_numbers(WpeSeen *s, const long long v[WPE_SEEN_NUMBERS])
{
 memset(s, 0, sizeof *s);
 s->known = 1;
 s->seen_kind = (mode_t)v[0];
 s->seen_dev = (dev_t)v[1];
 s->seen_ino = (ino_t)v[2];
 s->seen_uid = (uid_t)v[3];
 s->seen_gid = (gid_t)v[4];
 s->seen_mode = (mode_t)v[5];
 s->seen_size = (off_t)v[6];
 s->seen_nlink = (nlink_t)v[7];
 s->seen_ctime.tv_sec = (time_t)v[8];
 s->seen_ctime.tv_nsec = (long)v[9];
 s->seen_mtime.tv_sec = (time_t)v[10];
 s->seen_mtime.tv_nsec = (long)v[11];
 s->seen_has_birth = v[12] != 0;
 s->seen_birth_trust = seen_birth_trust_of(v[13]);
 s->seen_birth.tv_sec = (time_t)v[14];
 s->seen_birth.tv_nsec = (long)v[15];
}

/** wpe_seen_same_but_disk - See we_seen.h. */
int wpe_seen_same_but_disk(const WpeSeen *then, const WpeSeen *now, dev_t *was, dev_t *is)
{
 *was = then->seen_dev;
 *is = now->seen_dev;
 if (!then->known || !now->known || then->seen_kind != now->seen_kind || then->seen_ino != now->seen_ino)
  return 0;
 if (!then->seen_has_birth || !now->seen_has_birth)
  return 1;
 return then->seen_birth.tv_sec == now->seen_birth.tv_sec && then->seen_birth.tv_nsec == now->seen_birth.tv_nsec;
}

/** wpe_seen_disk_renumber - See we_seen.h. */
void wpe_seen_disk_renumber(WpeSeen *s, dev_t was, dev_t is)
{
 if (s->known && s->seen_dev == was)
  s->seen_dev = is;
}

/**
 * wpe_seen_ident_of_seen - Extract the identity (device and inode) from a WpeSeen record.
 * @s: a recorded WpeSeen; @id: receives the device and inode.
 *
 * Lets callers that have a WpeSeen (from wpe_seen_look_name, _at, or _fd) get the
 * identity without reading the record's members directly. The identity is only
 * set when the record is known.
 */
void wpe_seen_ident_of_seen(const WpeSeen *s, WpeSeenIdent *id)
{
 id->ident_dev = 0;
 id->ident_ino = 0;
 id->ident_known = 0;
 if (!s->known)
  return;
 id->ident_dev = s->seen_dev;
 id->ident_ino = s->seen_ino;
 id->ident_known = (id->ident_dev != 0 || id->ident_ino != 0);
}

/**
 * wpe_seen_names_same_now - Do two paths lead to one object right now?
 *
 * Lets the File Manager refuse to copy a file onto itself, whatever the two
 * spellings of its name.  Links are followed.  A path that cannot be looked
 * at is not the same as anything.
 */
int wpe_seen_names_same_now(const char *a, const char *b)
{
 struct stat sa, sb;

 if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
  return(0);
 return(wpe_seen_same_now(&sa, &sb));
}

/* ---- a folder held open ---------------------------------------------- */

/**
 * wpe_seen_hold_dir - Keep a folder open so no other folder can take its number.
 *
 * The assistant's checkpoint holds its workspace this way: the revert then
 * writes only into the folder the checkpoint saw, even if it was removed and
 * made again.  The descriptor is closed on exec, so a child never gets it.
 * It keeps a removable or network workspace busy until it is released.
 * Return: 0, or -1 with errno set and nothing held.
 */
int wpe_seen_hold_dir(const char *path, WpeSeenHeld *h)
{
 h->fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 return(h->fd < 0 ? -1 : 0);
}

/**
 * wpe_seen_held_is - Is this path the folder that is held?
 *
 * Complete on every system: while the descriptor is open the number cannot
 * go to another folder.  A descriptor that no longer answers (a stale network
 * handle, a forced unmount) proves nothing, so the answer is 0.
 */
int wpe_seen_held_is(const WpeSeenHeld *h, const char *path)
{
 struct stat held, named;

 if (h->fd < 0)
  return(0);
 if (fstat(h->fd, &held) != 0 || stat(path, &named) != 0)
  return(0);
 return(wpe_seen_same_now(&held, &named));
}

/**
 * wpe_seen_release - Let go of a held folder.
 *
 * Safe on a hold that holds nothing.  Called when a checkpoint ends, so the
 * workspace can be unmounted again.
 */
void wpe_seen_release(WpeSeenHeld *h)
{
 if (h->fd >= 0)
  close(h->fd);
 h->fd = -1;
}
