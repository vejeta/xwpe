/* we_seen.h -- is this the object the editor saw earlier?

   A file system gives an inode number back after the file is gone, so
   "same device and same inode" proves nothing about a record kept from an
   earlier moment.  This is the one place that records what a look found and
   judges a later look against it.  Every other file keeps a WpeSeen and asks
   wpe_seen_judge; none reads the number, the stamps or the birth time.

   The judge answers with three values.  SAME is proof enough to write over
   the object, UNSURE is "not proven the object seen" and every guard that
   writes treats it as replaced, OTHER is a different object.  The rule: an
   object made after the look has a status-change time at or after the first
   one's, the kernel stamps that time and no call lets a user set it, so a
   record whose stamps and owner still agree is the object seen, and a file
   touched since is told from a new one by its birth time where the system
   has one.  Where the owner of a file can set the birth time, or the file
   system keeps one owner for every file (vfat, exfat, some network mounts), a
   twin made by that owner is not told apart.

   Plain C: <sys/stat.h> and we_path.h only, no curses and no editor type, so
   a unit test links it alone, as it does we_path.c. */
#ifndef WE_SEEN_H
#define WE_SEEN_H

#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "we_path.h"

/** The answer of a judge. */
typedef enum { WPE_SEEN_SAME = 1, WPE_SEEN_OTHER, WPE_SEEN_UNSURE } WpeSeenIs;

/**
 * WpeSeenBirthTrust - Who can move a birth time on this system, and which way.
 *
 * What the user gets: where no system call moves a birth time forward, a file
 * the run made later is told from a file it removed, even when the file system
 * handed the new file the old one's number.  When unsure, the class is the
 * weaker one (ANY_WAY): a wrong strong class tells a real move as a removal.
 */
typedef enum {
 WPE_SEEN_BIRTH_KERNEL = 0,   /* only the kernel sets it (statx on the local file systems) */
 WPE_SEEN_BIRTH_BACK_ONLY,    /* its owner can set it earlier, and no system call sets it later */
 WPE_SEEN_BIRTH_ANY_WAY       /* its owner can set it either way, or the way is not established */
} WpeSeenBirthTrust;

/**
 * WpeSeen - One object as a look found it.
 *
 * The members carry the prefix seen_ so the fitness rule can keep every
 * reader of them inside we_seen.c.  A record with known 0 was never taken,
 * or the look failed: the judge never answers SAME for it.
 */
typedef struct {
 int    known;
 mode_t seen_kind;                  /* S_IFMT of the object */
 dev_t  seen_dev;
 ino_t  seen_ino;
 uid_t  seen_uid;
 gid_t  seen_gid;
 mode_t seen_mode;                  /* the twelve permission and special bits */
 off_t  seen_size;
 nlink_t seen_nlink;                /* how many names the object had; not judged, only told */
 struct timespec seen_ctime;        /* status change: only the kernel sets it */
 struct timespec seen_mtime;
 int    seen_has_birth;             /* the system said when the object was made */
 WpeSeenBirthTrust seen_birth_trust; /* who can move that time on this system, and which way */
 struct timespec seen_birth;
} WpeSeen;

/**
 * WpeSeenName - A name itself, never what it leads to, with a link's target.
 *
 * has_text is 1 only when the whole target was read and its length is the
 * size the look reported, so a link swapped between the two calls does not
 * pass for the first.
 */
typedef struct {
 WpeSeen seen;
 int     has_text;
 size_t  len;
 char    text[WPE_PATH_SIZE];
} WpeSeenName;

/** A folder kept open so its number cannot be given to another folder. */
typedef struct {
 int fd;
} WpeSeenHeld;

/** The value of a WpeSeenHeld that holds nothing. */
#define WPE_SEEN_HELD_NONE { -1 }

/* The test seams of this owner are rows of the seam owner (we_testseam.h):
   seen-no-birth makes every look drop the birth time, so a Linux run plays a
   system that has none (OpenBSD, ext3, most FUSE); seen-birth-back-only makes
   every statx birth BACK_ONLY, so a Linux run plays FreeBSD, where the owner
   can move a birth back and no call moves it forward; read-no-pipe-identity
   makes every pipe look like one on NetBSD and OpenBSD, where each has device
   0 and number 0, so a Linux run plays them. */

/**
 * WpeSeenIdent - Device and number of a descriptor held now, for the start table.
 *
 * Not a record kept from an earlier moment (that is WpeSeen): the editor
 * compares it with the same descriptor while it still holds that descriptor
 * open.  ident_known is 0 for an object with device 0 and number 0 (a pipe on
 * NetBSD and OpenBSD), which has no identity to compare.
 */
typedef struct {
 int   ident_known;
 dev_t ident_dev;
 ino_t ident_ino;
} WpeSeenIdent;

void wpe_seen_ident_of(const struct stat *st, WpeSeenIdent *id);
void wpe_seen_ident_of_device(const struct stat *st, WpeSeenIdent *id);
int  wpe_seen_ident_known(const WpeSeenIdent *id);
int  wpe_seen_ident_same(const WpeSeenIdent *a, const WpeSeenIdent *b);
int  wpe_seen_ident_on_device(const struct stat *st, const WpeSeenIdent *dev);

int  wpe_seen_look_fd(int fd, WpeSeen *s);
int  wpe_seen_look_name(const char *path, int follow, WpeSeen *s);
int  wpe_seen_look_at(int dirfd, const char *leaf, int follow, WpeSeen *s);
/* 1 when two spellings name one entry now, on a disk that takes them for one (macOS: letter case, the two ways to write
   an accent).  0 for two names of one file, which are two entries.  @dirfd as for wpe_seen_look_at. */
int  wpe_seen_one_entry(int dirfd, const char *a, const char *b);
/* The folder of the resolved, judged place @real, reached from the root without following a link,
   and in @leaf its name there: a file opened by @leaf in it is the one that was judged.  The
   descriptor serves for names in the folder only.  -1 with errno, @by_link 1 when a link was put
   on the way since.  The second is the walk itself, below the open folder @rootfd; @as is O_RDONLY
   for a folder that is to be used itself. */
int  wpe_seen_place_folder(const char *real, const char **leaf, int *by_link);
int  wpe_seen_folder_below(int rootfd, const char *rel_dir, size_t len, int as, int *by_link);
/* The same for a listed entry: a mount point is shown as the kernel holds it, so a
   list of the folder above a dead mount does not wait for that mount. */
int  wpe_seen_look_listed(int dirfd, const char *leaf, int follow, WpeSeen *s);
/* 1 when the name is a mount point, told without a word to the mount; 0 where the system cannot tell that.
   Linux asks the kernel about the name; the BSDs and macOS look the name up in the table of mounts. */
int  wpe_seen_is_mount_point(int dirfd, const char *leaf);
/* Where the table is a list (WPE_PLATFORM_MOUNT_LIST), for a child that has just been forked: take the
   table with you, then ask of each name.  wpe_seen_taken_mount answers for the folder @folder (its whole
   name without a slash at the end, "" for the root) followed by @rest ("": the folder itself): 0 when
   that is no mount point, else a number of that mount point that every child tells alike.  Both do
   nothing elsewhere. */
void wpe_seen_mounts_take(void);
unsigned long long wpe_seen_taken_mount(const char *folder, const char *rest);
/* Hand every mount point of the system's table to @each; no mount is asked anything.
   Where the system has no such table to read (WPE_PLATFORM_MOUNT_TABLE) nothing is handed. */
void wpe_seen_mounts(void (*each)(const char *point, void *data), void *data);
/* 1 when the mount at the whole name @point is of a kind this machine's own kernel keeps on a disk
   or in memory (ext4, tmpfs), so that a look at it needs no asking first; 0 for a network or FUSE
   one, an automount point, an unknown kind, no mount, and where the system has no table to read. */
int  wpe_seen_mount_is_local(const char *point);
/* The same out of the lines of @table, which are written as in /proc/self/mounts; 0 where the system
   hands its table as a list. */
int  wpe_seen_table_tells_local(FILE *table, const char *point);
/* The number of the mount the whole name @path lies on, read from the table alone: a folder
   mounted anew at the same place has another as long as anybody sleeps in the old one.
   0 where the system does not tell (a BSD may keep the number from a plain user). */
long wpe_seen_mount_number(const char *path);
/* 1 when what the whole name @path leads to lies on a mount of this machine's own kinds (wpe_seen_mount_is_local):
   the longest mount point of the table that holds the real path.  A link is followed while it lies on such a mount;
   nothing on another mount is asked anything.  0 for another mount and for a table that cannot be read.  Where
   the system has no table to read always 1: there nothing is known of a folder but how fast it answers. */
int  wpe_seen_path_is_local(const char *path);
void wpe_seen_name_look(const char *path, WpeSeenName *n);
void wpe_seen_from_stat(WpeSeen *s, const struct stat *st);
void wpe_seen_forget(WpeSeen *s);
void wpe_seen_make_stale(WpeSeen *s);
int  wpe_seen_is_stale(const WpeSeen *s);      /* 1 from then on, until the window holds a file again */
int  wpe_seen_known(const WpeSeen *s);
unsigned long wpe_seen_fold(unsigned long seed, const WpeSeen *s);
mode_t wpe_seen_kind(const WpeSeen *s);
mode_t wpe_seen_mode(const WpeSeen *s);
nlink_t wpe_seen_nlink(const WpeSeen *s);
off_t wpe_seen_size(const WpeSeen *s);
time_t wpe_seen_mtime(const WpeSeen *s);
int  wpe_seen_same_text_stamps(const WpeSeen *a, const WpeSeen *b);
int  wpe_seen_coarse_time(const WpeSeen *s);
/* 1 when the object of @s was last changed (its text, its bits, its names) no later than that of @mark.  Two objects:
   a file that was written before its folder was closed, by the look at the folder.  0 when a look is missing. */
int  wpe_seen_changed_by_then(const WpeSeen *s, const WpeSeen *mark);
/* A moment, as the kernel stamps new objects with it. */
typedef struct { struct timespec moment_at; } WpeSeenMoment;
void wpe_seen_moment_now(WpeSeenMoment *m);
/* The moment @ms milliseconds before it. */
void wpe_seen_moment_back(WpeSeenMoment *m, long ms);
/* 1 when the object of @s was last changed no later than @m. */
int  wpe_seen_changed_no_later(const WpeSeen *s, const WpeSeenMoment *m);
/* The moment the object of @s was made; when the system does not tell it, a moment that nothing was made before.  For
   an object of the editor's own: a birth that its owner could set counts, for the editor sets none. */
void wpe_seen_moment_of_birth(WpeSeenMoment *m, const WpeSeen *s);
/* 1 when @m is a moment, 0 for the one that nothing was made before. */
int  wpe_seen_moment_known(const WpeSeenMoment *m);
/* 1 when the object of @s was made before @m, by a birth time only the kernel sets: whoever made it, it was not
   somebody who began after @m.  0 when it was made later, or the system does not tell. */
int  wpe_seen_made_before(const WpeSeen *s, const WpeSeenMoment *m);
/* The two dates that speak for an object older than @m, and prove nothing: its birth, also one its owner can set (macOS,
   the BSDs), and the date of its text, which a move from another disk keeps.  Ask them before a text is written over. */
int  wpe_seen_birth_lies_before(const WpeSeen *s, const WpeSeenMoment *m);
int  wpe_seen_text_lies_before(const WpeSeen *s, const WpeSeenMoment *m);
/* The date of the text of @s, for a caller that keeps it for later. */
void wpe_seen_text_time(const WpeSeen *s, struct timespec *at);
/* 1 when the system tells when the object of @s was made, so that a 0 of wpe_seen_made_before means "later". */
int  wpe_seen_birth_told(const WpeSeen *s);
int  wpe_seen_object_key(const WpeSeen *s, unsigned long long *dev, unsigned long long *ino);
/* ---- a change dated against the time in which something was at work ----
   Only where this machine's own clock stamps the files, and only with the change time, which no program sets. */
/* 1 when the file system at @path is a local one whose change times this machine's clock stamps. */
int  wpe_seen_disk_stamps_here(const char *path);
/* The same for a file system by the number statfs gives it (f_type). */
int  wpe_seen_fs_stamps_here(unsigned long type);
/* The same where a file system has a name: @os is WPE_PLATFORM_SYSTEM_* (we_platform.h), @name the f_fstypename that
   statfs or statvfs gives. */
int  wpe_seen_named_fs_stamps_here(int os, const char *name);
/* 1 when the object of @s was last changed no earlier than @from and no later than @to.  Times in whole seconds are
   a doubt in the second of either end.  0 when the look is missing. */
int  wpe_seen_changed_within(const WpeSeen *s, const WpeSeenMoment *from, const WpeSeenMoment *to);
/* 1 when the text of @s is stamped no earlier than @from and no later than @to, with whole seconds as above.  A
   program may set that time, so it proves nothing about who changed the file; one outside every time of work is used
   to doubt. */
int  wpe_seen_text_within(const WpeSeen *s, const WpeSeenMoment *from, const WpeSeenMoment *to);
/* 1 when the object of @s was last changed no later than @m. */
int  wpe_seen_changed_no_later(const WpeSeen *s, const WpeSeenMoment *m);

WpeSeenIs wpe_seen_judge(const WpeSeen *then, const WpeSeen *now);
WpeSeenIs wpe_seen_judge_untouched(const WpeSeen *then, const WpeSeen *now);
WpeSeenIs wpe_seen_judge_proved(const WpeSeen *then, const WpeSeen *now);
WpeSeenIs wpe_seen_judge_contradicted(const WpeSeen *then, const WpeSeen *now);
WpeSeenIs wpe_seen_judge_after_own_change(const WpeSeen *before, const WpeSeen *after);
WpeSeenIs wpe_seen_name_judge(const WpeSeenName *then, const WpeSeenName *now);
/* 1 when an object of which the editor just took one name differs, at another name, in nothing but that: @seen is
   what was remembered for the other name, @before the look right before the removal, @after the look at the other
   name now, @held 1 when the removal was a move, which leaves as many names. */
int  wpe_seen_only_lost_a_name(const WpeSeen *seen, const WpeSeen *before, const WpeSeen *after, int held);

int  wpe_seen_same_now(const struct stat *a, const struct stat *b);
int  wpe_seen_names_same_now(const char *a, const char *b);

int  wpe_seen_hold_dir(const char *path, WpeSeenHeld *h);
int  wpe_seen_held_is(const WpeSeenHeld *h, const char *path);
void wpe_seen_release(WpeSeenHeld *h);

/**
 * wpe_seen_ident_of_seen - Extract the identity (device and inode) from a WpeSeen record.
 * @s: a recorded WpeSeen; @id: receives the device and inode.
 *
 * Lets callers that have a WpeSeen (from wpe_seen_look_name, _at, or _fd) get the
 * identity without reading the record's members directly. The identity is only
 * set when the record is known.
 */
void wpe_seen_ident_of_seen(const WpeSeen *s, WpeSeenIdent *id);

/* ---- a look that is written down and read by another editor ----
   The record of an open run (we_ai_openrun.h) keeps looks on disk.  Its numbers go in a fixed order, and only
   here is it known which is which. */
#define WPE_SEEN_NUMBERS 16
void wpe_seen_to_numbers(const WpeSeen *s, long long v[WPE_SEEN_NUMBERS]);     /* of a known look */
void wpe_seen_from_numbers(WpeSeen *s, const long long v[WPE_SEEN_NUMBERS]);   /* a known look from them */

/**
 * wpe_seen_same_but_disk - Is this the same folder, though its disk may have another number since a restart?
 * @then/@now: the look that was written down and the look now; @was/@is: receive the two device numbers.
 * Return: 1 when the kind, the inode and, where both looks have one, the time of birth agree.  Never by a name.
 */
int  wpe_seen_same_but_disk(const WpeSeen *then, const WpeSeen *now, dev_t *was, dev_t *is);

/** wpe_seen_disk_renumber - Give a look that was made on the disk @was its number of now, @is; any other look stays. */
void wpe_seen_disk_renumber(WpeSeen *s, dev_t was, dev_t is);

#endif
