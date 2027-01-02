/* we_write.c -- the one owner of "write the user's text, and what happens
   when the write fails".
   Copyright (C) 1993 Fred Kruse
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; you can redistribute it and/or modify it under the
   terms of the GNU General Public License, see the file COPYING.

   Everything that puts a window's text, a block of it or a string on disk
   for the user goes through here, and the outcome is one of three values a
   caller reads: written, declined or failed (we_write.h). */

/* This file defines the functions the type check of we_write.h wraps. */
#define WPE_WRITE_DEFINING_SHOWN 1
#define WPE_PLATFORM_WANTS_FOLDER_WAY   /* a folder that is only gone through (write_folder_enter) */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "messages.h"
#include "edit.h"
#include "we_ai_ownnames.h"
#include "we_buffer.h"
#include "we_child.h"
#include "we_far.h"
#include "we_fmt.h"
#include "we_lineend.h"
#include "we_path.h"
#include "we_places.h"
#include "we_platform.h"   /* flock, where the C library has none */
#include "we_read.h"
#include "we_runhash.h"
#include "we_testseam.h"
#include "we_write.h"

/** The bytes the backup copy and the restore move at a time. */
#define WPE_WRITE_COPY_CHUNK 16384

/** A copy the owner makes is private to the user until it is complete. */
#define WPE_WRITE_COPY_MODE 0600

/** The window flag of a read-only window (what the write owner refuses). */
#define WPE_WRITE_WINDOW_READ_ONLY 8

/** What a window's write watches for while it runs: the end of the editor.  Defined with the
    rest of that concern (write_end_tick), named here for the byte loops that look up from
    their work. */
typedef struct {
 FENSTER    *f;       /* the window whose text is written */
 const char *path;    /* the file a Save writes, NULL for any other write */
 int         kept;    /* the end was asked for and the text was kept, once */
 int         noted;   /* a note for the next start says that this Save runs */
} WriteEndWatch;
static WriteEndWatch *write_end_watch;   /* the window write that runs now, or NULL */
static void write_end_tick(void *arg);
static void write_end_look(void);

/** The permission bits a restore by rename would change for someone else. */
#define WPE_WRITE_SHARED_BITS (S_IWGRP | S_IWOTH)

/* The steps a test makes fail in this owner are rows of the seam owner
   (we_testseam.h): restore makes the restore fail, for the test that shows
   what the user is told when the old content cannot be put back; swap-bak
   has a file called <bak>.swap take the .bak's name before the restore looks
   at it, as another user of the folder could do between the backup and the
   restore; window-from-pipe starts a file window as one read from a pipe
   (wpe_write_window_test_from_pipe), for the rows of the pipe window's faces
   while no reader exists. */

/** The states of a window's file (FENSTER.window_file_state): a file the
    editor reads and writes by its name; a label the editor writes itself,
    with no file behind it; text that came from a pipe and has no file yet;
    a window File > New made, which holds a placeholder title and no name of
    the user's (the editor still keeps a recovery copy of it). */
enum {
 WRITE_WINDOW_FILE = 0,
 WRITE_WINDOW_LABEL,
 WRITE_WINDOW_FROM_PIPE,
 WRITE_WINDOW_UNNAMED
};
#define WPE_WRITE_TEST_SWAP_SUFFIX   ".swap"

/** The errno a refused save carries when its name leads to another file by
    the time the backup reads it.  Callers that test err see a failure; the
    user is told the editor's own sentence (write_failed_head), never this. */
#define WPE_WRITE_REPLACED_ERR EBUSY

/* --- SIGXFSZ -------------------------------------------------------------- */

/* The guard this owner's writes wear is the one policy of we_write.h
   (wpe_write_guard_enter, wpe_write_guard_leave): the File Manager's copy of
   a file and a trace line the user asked for wear it too, and they are
   written by other units. */

/* --- small helpers -------------------------------------------------------- */

/** write_base_name - The last part of a path, for a sentence about one file. */
static const char *write_base_name(const char *path)
{
 const char *slash = strrchr(path, '/');

 return(slash ? slash + 1 : path);
}

/** write_set_path - Record in the outcome where the text was going. */
static void write_set_path(WpeWriteOutcome *o, const char *path)
{
 snprintf(o->path, sizeof o->path, "%s", path);
}

/** write_error_number - The errno of a failure that left none: EIO. */
static int write_error_number(int err)
{
 return(err != 0 ? err : EIO);
}

/**
 * write_copy_fd_sum - Copy what is left of one descriptor to another, and
 * add the bytes to a digest as they go.
 * @from, @to, @read_failed: as for wpe_write_copy_fd; @sum: the digest the
 * copied bytes are added to, or NULL for none.
 * Return: 0, or the errno of the read or the write that failed.
 *
 * What the user gets: the digest of an old text is the digest of the very
 * bytes the safety copy holds, never of a second read that could see another
 * text.
 */
static int write_copy_fd_sum(int from, int to, int *read_failed, WpeRunHashStream *sum,
                             int stoppable)
{
 char buf[WPE_WRITE_COPY_CHUNK];
 ssize_t got, put;
 size_t done;
 int full_at = (stoppable ? wpe_test_fault_count(WPE_TEST_FAULT_COPY_NO_ROOM) : 0);

 if (read_failed != NULL)
  *read_failed = 0;
 for (;;)
 {
  if (write_end_watch != NULL)
   write_end_tick(NULL);          /* a Save's backup copy: the end may be asked for now */
  if (stoppable)
   wpe_test_slow(WPE_TEST_FAULT_COPY_SLOW);
  if (stoppable && wpe_write_work_stop != NULL && wpe_write_work_stop())
   return(ECANCELED);
  if (full_at > 0 && --full_at == 0)
   return(ENOSPC);
  got = read(from, buf, sizeof buf);
  if (got < 0 && errno == EINTR)
   continue;
  if (got < 0)
  {
   if (read_failed != NULL)
    *read_failed = 1;
   return(errno);
  }
  if (got == 0)
   return(0);
  if (sum != NULL)
   wpe_runhash_stream_add(sum, buf, (size_t)got);
  for (done = 0; done < (size_t)got; done += (size_t)put)
  {
   put = write(to, buf + done, (size_t)got - done);
   if (put < 0 && errno == EINTR)
   {
    put = 0;
    continue;
   }
   if (put < 0)
    return(errno);
   if (put == 0)
    return(EIO);
  }
 }
}

/**
 * wpe_write_copy_fd - Copy what is left of one descriptor to another.
 * @from, @to: open descriptors; @read_failed: receives 1 when the error
 * was the read's, 0 when it was the write's, or NULL when the caller does
 * not care.
 * Return: 0, or the errno of the read or the write that failed.
 *
 * The one byte loop of the editor's copies: the backup, the restore and
 * the File Manager's Copy and Move all go through it, so a read error, a
 * full disk and a size limit end the loop at once and say which.
 */
int wpe_write_copy_fd(int from, int to, int *read_failed)
{
 return(write_copy_fd_sum(from, to, read_failed, NULL, 0));
}

/**
 * wpe_write_copy_fd_stoppable - As wpe_write_copy_fd, for a copy the user may
 * stop: it asks before each block (we_cancel.c) and answers ECANCELED.
 * @from, @to, @read_failed: as wpe_write_copy_fd.
 *
 * Only the File Manager's copy and move ask; the backup and the restore of a
 * Save never do, so a stop can never leave half of a safety copy.
 */
int wpe_write_copy_fd_stoppable(int from, int to, int *read_failed)
{
 return(write_copy_fd_sum(from, to, read_failed, NULL, 1));
}

/* --- the mode of a file: the one owner of chmod ----------------------------- */

/** The special permission bits: setuid, setgid and sticky. */
#define WRITE_SPECIAL_BITS (S_ISUID | S_ISGID | S_ISVTX)

/** The nine permission bits a user can always ask for. */
#define WRITE_NINE_BITS 0777

/** The twelve bits of a mode. */
#define WRITE_TWELVE_BITS 07777

/** What a new file is asked to be before the umask takes its share. */
#define WRITE_NEW_FILE_MODE 0666

/** getgroups with no list says how many groups the caller is in. */
#define WRITE_NO_GROUPS 0

/** Room for "user <name>" or "group <name>" in a sentence. */
#define WRITE_WHO_WORDS 96

/** How a mode reaches its file: through a descriptor that was opened, or,
    for a file that cannot be opened, through its name. */
typedef enum { WRITE_MODE_BY_FD, WRITE_MODE_BY_NAME } WriteModeHow;

/** The place a mode is applied to.  By descriptor it is an open file or
    folder.  By name it is a file the user named, with what lstat said of it
    before anything was opened, so that the name can be checked afterwards. */
typedef struct {
 WriteModeHow how;
 int          fd;        /* the descriptor, for BY_FD; -1 when none was opened */
 const char  *name;      /* the name, for BY_NAME and for the open */
 WpeSeen      first;     /* what the name was when it was first looked at, before it was opened */
 const WpeSeen *shown;   /* what the user was shown when naming the file, or NULL */
 char         real[WPE_PATH_SIZE];  /* where a link the user named leads */
 int          replaced;  /* the name stopped leading to the file `first` describes */
 mode_t       replaced_kind;  /* S_IFMT of what holds the name then; 0 when none, or gone */
 int          replaced_unsure;  /* with replaced: the judge could not tell the file from the first, it did
                                   not say it was another */
 WpeSeen      after;     /* the look that proved, after a change by name, that the name still led to
                            the file: what the window's record is renewed from */
} WriteModeTarget;

/** What the name leads to now, compared with what lstat saw of it first. */
typedef enum {
 WRITE_NAME_GONE,    /* lstat fails: nothing is at the name */
 WRITE_NAME_SAME,    /* the file lstat saw first, and not a link */
 WRITE_NAME_CHANGED  /* another file, a link included, holds the name */
} WriteNameNow;

/**
 * write_mode_set - The one chmod, fchmod or fchmodat of the editor's files.
 * @t: the file or the name; @mode: the bits to ask for.
 * Return: 0, or the errno.
 *
 * Every change of a file's permissions the write and the file owners make
 * goes through here, so a bit the system refuses is met in one place.  A
 * name is changed without following a link (AT_SYMLINK_NOFOLLOW): Linux and
 * glibc refuse such a call on a link with EOPNOTSUPP, nothing changed; the
 * BSDs and macOS give lchmod's meaning and change the link itself.  Either
 * way a link that took the name is never followed, and the caller checks
 * afterwards that the name still led to the file it read.
 */
static int write_mode_set(const WriteModeTarget *t, mode_t mode)
{
 int rc;

 if (t->how == WRITE_MODE_BY_NAME)
  rc = fchmodat(AT_FDCWD, t->name, mode, AT_SYMLINK_NOFOLLOW);
 else
  rc = fchmod(t->fd, mode);
 return(rc == 0 ? 0 : errno);
}

/** write_mode_read - The mode the file has now.  Return: 0, or the errno. */
static int write_mode_read(const WriteModeTarget *t, struct stat *st)
{
 int rc;

 if (t->how == WRITE_MODE_BY_NAME)
  rc = lstat(t->name, st);
 else
  rc = fstat(t->fd, st);
 return(rc == 0 ? 0 : errno);
}

/**
 * write_mode_refusal - Is this errno a system saying "not this special bit"?
 * @err: what a chmod returned.
 * Return: 1 for EPERM, and for EFTYPE where the system has it (the BSDs
 * refuse a sticky bit on a regular file with it); 0 for every other errno,
 * which is a real failure (EIO, EROFS, ENOENT).
 */
static int write_mode_refusal(int err)
{
#ifdef EFTYPE
 if (err == EFTYPE)
  return(1);
#endif
 return(err == EPERM);
}

/**
 * wpe_write_caller_in_group - Is the user in this group?
 * @gid: a group number.
 * Return: 1 when it is the effective group or one of the supplementary
 * groups, else 0.
 *
 * Lets the sentence say "this user is not in group 12" when a setgid bit
 * cannot be kept, the real reason on every system, without reading
 * /etc/group.
 */
int wpe_write_caller_in_group(gid_t gid)
{
 gid_t *list;
 int count, i, found = 0;

 if (getegid() == gid)
  return(1);
 count = getgroups(WRITE_NO_GROUPS, NULL);
 if (count <= 0)
  return(0);
 list = malloc((size_t)count * sizeof *list);
 if (list == NULL)
  return(0);
 count = getgroups(count, list);
 for (i = 0; i < count; i++)
  if (list[i] == gid)
   found = 1;
 free(list);
 return(found);
}

/**
 * write_mode_read_back - Say which special bits the file does not have.
 * @t: the file; @mode: what was asked for; @k: receives lost, gid, in_group.
 * Return: 0, or the errno of the read.
 *
 * A system that returns 0 and drops the bit (Linux, for a user outside the
 * file's group) and one that refuses it with EPERM end alike: the bit is not
 * on the file, and the caller can say so.
 */
static int write_mode_read_back(const WriteModeTarget *t, mode_t mode, WpeModeKept *k)
{
 struct stat st;
 int err = write_mode_read(t, &st);

 if (err != 0)
  return(err);
 k->lost |= (mode & WRITE_SPECIAL_BITS) & ~(st.st_mode & WRITE_SPECIAL_BITS);
 k->gid = st.st_gid;
 k->in_group = wpe_write_caller_in_group(st.st_gid);
 return(0);
}

/**
 * write_mode_apart - Set the nine bits, then each special bit by itself.
 * @t: the file; @mode: the twelve bits wanted; @k: receives lost, err, changed.
 * Return: 0, or the errno of a call that is a real failure.
 *
 * A system that refuses one special bit refuses the whole call; asking for
 * the bits one at a time keeps the ones it does take (setuid stays when
 * setgid is refused).  The nine bits go first and alone: their refusal is the
 * user's request refused, and nothing was changed.
 */
static int write_mode_apart(const WriteModeTarget *t, mode_t mode, WpeModeKept *k)
{
 static const mode_t bits[] = { S_ISUID, S_ISGID, S_ISVTX };
 mode_t accepted = 0;
 size_t i;
 int err = write_mode_set(t, mode & WRITE_NINE_BITS);

 if (err != 0)
  return(err);
 k->changed = 1;
 for (i = 0; i < sizeof bits / sizeof bits[0]; i++)
 {
  if ((mode & bits[i]) == 0)
   continue;
  err = write_mode_set(t, (mode & WRITE_NINE_BITS) | accepted | bits[i]);
  if (err == 0)
   accepted |= bits[i];
  else if (write_mode_refusal(err))
  {
   k->lost |= bits[i];
   k->err = err;
  }
  else
   return(err);
 }
 return(0);
}

/**
 * write_mode_apply - Give a file the mode asked for, keeping what the system
 * lets this user keep.
 * @t: the file; @mode: the twelve bits wanted; @k: what was not kept.
 * Return: 0 when the nine bits are on, whatever happened to the special bits
 * (k says); else the errno of a real failure.
 *
 * With no special bit asked for this is one call and no read-back, as the
 * editor always did.  With one, the whole mode is asked for first, which is
 * what a system that takes it needs and leaves the file untouched when it
 * refuses; only a refusal that names a special bit sends the call apart.
 * The mode is read back after, so a bit dropped in silence is found too.
 */
static int write_mode_apply(const WriteModeTarget *t, mode_t mode, WpeModeKept *k)
{
 int err;

 memset(k, 0, sizeof *k);
 k->asked = mode & WRITE_SPECIAL_BITS;
 if ((mode & WRITE_SPECIAL_BITS) == 0)
  return(write_mode_set(t, mode & WRITE_NINE_BITS));
 err = write_mode_set(t, mode & WRITE_TWELVE_BITS);
 if (err == 0)
  k->changed = 1;
 else if (write_mode_refusal(err))
  err = write_mode_apart(t, mode, k);
 if (err != 0)
  return(err);
 return(write_mode_read_back(t, mode, k));
}

/**
 * wpe_write_set_mode_fd - Give an open file or folder its mode and say which
 * special bits it could not keep.
 * @fd: the file; @mode: the twelve bits; @k: receives what was not kept.
 * Return: 0, or the errno when even the nine bits were refused.
 *
 * For the folder a copy made, the wastebasket and the saved text: the user
 * gets every bit the system takes, and the caller can name the one it did
 * not, instead of the whole operation failing on it.
 */
int wpe_write_set_mode_fd(int fd, mode_t mode, WpeModeKept *k)
{
 WriteModeTarget t;

 t.how = WRITE_MODE_BY_FD;
 t.fd = fd;
 t.name = NULL;
 return(write_mode_apply(&t, mode, k));
}

/** The flags every descriptor taken for a change of mode shares: a link is
    never followed, a FIFO is never waited on, and nothing becomes the
    terminal of the editor. */
#define WRITE_MODE_OPEN_FLAGS (O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)

/**
 * write_mode_verdict - Is this the file the name led to the first time?
 * @first: what the name was then; @now: what the file in hand is.
 * Return: the judge's answer of we_seen.c, with a link always OTHER.
 *
 * Lets a change of mode go only to the file the user named (SAME).  A file
 * that took the name in the moment between the first look and the open is
 * another object even if the file system gave it the first one's number, and
 * one the judge cannot tell from the first (UNSURE) is refused as well; the
 * caller keeps the two apart for the sentence.
 */
static WpeSeenIs write_mode_verdict(const WpeSeen *first, const WpeSeen *now)
{
 if (wpe_seen_kind(now) == S_IFLNK)
  return(WPE_SEEN_OTHER);
 return(wpe_seen_judge(first, now));
}

/**
 * write_name_look - Look at what holds a name right now, without following a link.
 * @path: the name; @now: receives the record of what the name is.
 * Return: 1 when something holds the name, 0 when the look fails.
 *
 * The one look every decision of "another file took the name" is made
 * from, in the mode owner and in the write owner (write_mode_name_changed
 * calls it).  What a system's open or chmod answered
 * for such a file (ELOOP, EMLINK, EFTYPE, ENXIO, EOPNOTSUPP) is one system's
 * word for it and is never asked.
 */
static int write_name_look(const char *path, WpeSeen *now)
{
 return(wpe_seen_look_name(path, 0, now) == 0);
}

/**
 * write_name_in - The name a system call is given for a file of a write.
 * @dirfd: the folder held open, or AT_FDCWD; @path: the file's path, or its name in @dirfd.
 * Return: @path with AT_FDCWD, else its last part, looked up in @dirfd and nowhere else.
 *
 * What the user gets: the sentences name the whole path while the calls stay in the folder that was judged.
 */
static const char *write_name_in(int dirfd, const char *path)
{
 const char *slash = (dirfd == AT_FDCWD ? NULL : strrchr(path, '/'));

 return(slash ? slash + 1 : path);
}

/**
 * write_open_in - Open a name for the write owner: a path by open(), a name in an open folder by openat().
 * @dirfd: the folder, or AT_FDCWD when @path is a path; @path: see write_name_in; @flags/@mode: as open().
 * Return: the descriptor, or -1 with errno.
 *
 * A path still goes through open(), the one call the owner's own tests stand in for, so the saves of
 * the editor behave exactly as before; only a caller that holds its folder open takes the other way.
 */
static int write_open_in(int dirfd, const char *path, int flags, mode_t mode)
{
 if (dirfd == AT_FDCWD)
  return(open(path, flags, mode));
 return(openat(dirfd, write_name_in(dirfd, path), flags, mode));
}

/** write_look_in - lstat() of a name of the write, in its held folder when it has one (see write_open_in). */
static int write_look_in(int dirfd, const char *path, struct stat *st)
{
 if (dirfd == AT_FDCWD)
  return(lstat(path, st));
 return(fstatat(dirfd, write_name_in(dirfd, path), st, AT_SYMLINK_NOFOLLOW));
}

/** write_unlink_in - unlink() of a name of the write, in its held folder when it has one. */
static int write_unlink_in(int dirfd, const char *path)
{
 if (dirfd == AT_FDCWD)
  return(unlink(path));
 return(unlinkat(dirfd, write_name_in(dirfd, path), 0));
}

/** write_rename_in - rename() between two names of the write, in its held folder when it has one. */
static int write_rename_in(int dirfd, const char *from, const char *to)
{
 if (dirfd == AT_FDCWD)
  return(rename(from, to));
 return(renameat(dirfd, write_name_in(dirfd, from), dirfd, write_name_in(dirfd, to)));
}

/**
 * write_name_kind_at - What kind of thing holds a name of an open folder right now.
 * @dirfd: the folder, open (or AT_FDCWD, when @leaf is a path); @leaf: the name in it.
 * Return: S_IFMT of what write_name_look sees (S_IFLNK for a link), or 0
 * when nothing holds the name.
 */
static mode_t write_name_kind_at(int dirfd, const char *leaf)
{
 WpeSeen now;

 if (wpe_seen_look_at(dirfd, leaf, 0, &now) != 0)
  return(0);
 return(wpe_seen_kind(&now));
}

/**
 * wpe_write_name_seen - Remember what a name was when the user was shown it.
 * @path: the name; @seen: receives the name itself, looked at without
 * following a link, with the text of a link.
 *
 * For the Attributes dialog, which shows the file a link leads to.  When the
 * user presses Ok the owner can then tell a link that was there all along
 * (only its target changed) from a link that took the name since, and the
 * sentence the user reads is true of what happened to the name.  The record
 * stays unknown when the name cannot be looked at.
 */
void wpe_write_name_seen(const char *path, WpeNameSeen *seen)
{
 wpe_seen_name_look(path, seen);
}

/**
 * write_mode_shown_kind - What kind of thing took the name after the dialog.
 * @path: the name the user was shown; @seen: what it was then, or NULL.
 * Return: S_IFMT of what holds the name now, but S_IFLNK only when that is
 * true of the name: the name was not a link when it was shown, or it is
 * another link than the one shown.  The same link with another target is 0
 * ("another file", not "a link").  Without @seen a link is never claimed (0):
 * the name may have been a link all along, and the sentence must not say
 * otherwise.
 *
 * Only the sentence is decided here.  A link made again with a number the
 * file system gave back is told from the one shown by its target text, which
 * the judge of we_seen.c compares; the change itself was refused before this
 * is asked.
 */
static mode_t write_mode_shown_kind(const char *path, const WpeNameSeen *seen)
{
 WpeNameSeen now;

 wpe_seen_name_look(path, &now);
 if (!wpe_seen_known(&now.seen))
  return(0);
 if (wpe_seen_kind(&now.seen) != S_IFLNK)
  return(wpe_seen_kind(&now.seen));
 if (seen == NULL || !wpe_seen_known(&seen->seen))
  return(0);
 if (wpe_seen_kind(&seen->seen) == S_IFLNK && wpe_seen_name_judge(seen, &now) == WPE_SEEN_SAME)
  return(0);
 return(S_IFLNK);
}

/** When the name is looked at again: before the editor changed the file's
    mode (the first look and this one differ only if another file took the
    name), or after (the change moved the file's own status-change time and
    mode, so wpe_seen_judge_after_own_change decides). */
typedef enum {
 WRITE_NAME_BEFORE_CHANGE,
 WRITE_NAME_AFTER_CHANGE
} WriteNameWhen;

/**
 * write_mode_name_changed - Did the name change hands since the user named it?
 * @t: the target; t->replaced_kind receives what holds the name now when
 * another file does; @when: whether the editor has changed the file's mode
 * since the first look.
 * Return: WRITE_NAME_CHANGED for a link, a socket, a hard link or any other
 * file put under the name, whatever the system said when it refused to
 * open it; WRITE_NAME_SAME for the file the first look saw;
 * WRITE_NAME_GONE when nothing is at the name (the open's own errno then
 * tells why).
 */
static WriteNameNow write_mode_name_changed(WriteModeTarget *t, WriteNameWhen when)
{
 WpeSeen now;
 WpeSeenIs is;

 if (!write_name_look(t->name, &now))
  return(WRITE_NAME_GONE);
 if (when == WRITE_NAME_AFTER_CHANGE && wpe_seen_kind(&now) != S_IFLNK)
  is = wpe_seen_judge_after_own_change(&t->first, &now);
 else
  is = write_mode_verdict(&t->first, &now);
 if (is == WPE_SEEN_SAME)
 {
  t->after = now;
  return(WRITE_NAME_SAME);
 }
 t->replaced_kind = wpe_seen_kind(&now);
 t->replaced_unsure = (is == WPE_SEEN_UNSURE);
 return(WRITE_NAME_CHANGED);
}

/**
 * write_mode_name_first - Look at the name the user gave, once.
 * @path: the name; @t: receives what lstat says and the name to open.
 * Return: 0, or the errno.
 *
 * A link the user named is followed here, once, as the Attributes dialog
 * and a single Copy always followed one: it leads to the file the user
 * means.  Everything after this treats a link as a file that was swapped in.
 */
static int write_mode_name_first(const char *path, WriteModeTarget *t)
{
 t->name = path;
 if (wpe_seen_look_name(path, 0, &t->first) != 0)
  return(errno);
 if (wpe_seen_kind(&t->first) != S_IFLNK)
  return(0);
 if (realpath(path, t->real) == NULL)
  return(errno);
 t->name = t->real;
 return(wpe_seen_look_name(t->name, 0, &t->first) == 0 ? 0 : errno);
}

/**
 * write_mode_open_descriptor - Open the file whose mode is to change.
 * @t: the target, with its first lstat.
 * Return: 0 with t->fd open, or the errno of the last open that failed.
 *
 * Read only first, which every file of ours allows.  A regular file the
 * user may write but not read (mode 0200) is opened write only after
 * EACCES: a descriptor of either kind takes fchmod.  A folder cannot be
 * opened for writing, so it has no second try.
 */
static int write_mode_open_descriptor(WriteModeTarget *t)
{
 int err;

 t->fd = open(t->name, O_RDONLY | WRITE_MODE_OPEN_FLAGS);
 if (t->fd >= 0)
  return(0);
 err = errno;
 if (err != EACCES || wpe_seen_kind(&t->first) != S_IFREG)
  return(err);
 t->fd = open(t->name, O_WRONLY | WRITE_MODE_OPEN_FLAGS);
 if (t->fd >= 0)
  return(0);
 return(errno);
}

/**
 * write_mode_descriptor_is_shown - Is the open file also the one the user was shown?
 * @t: the target; @opened: the record of the open descriptor.
 * Return: the judge's answer for the shown record against the descriptor,
 * SAME when nothing was shown.
 */
static WpeSeenIs write_mode_descriptor_is_shown(const WriteModeTarget *t, const WpeSeen *opened)
{
 if (t->shown == NULL)
  return(WPE_SEEN_SAME);
 return(write_mode_verdict(t->shown, opened));
}

/**
 * write_mode_check_descriptor - Is the open file the one the name led to?
 * @t: the target with t->fd open.
 * Return: 0, or ESTALE (and t->replaced, the descriptor closed) when the
 * name had been given to another file between the first look and the open,
 * or when the file held is not the one the user was shown.
 *
 * The descriptor itself is looked at: the number it carries cannot be given
 * to another file while it is open, so this is the proof of which file the
 * mode will reach.
 */
static int write_mode_check_descriptor(WriteModeTarget *t)
{
 WpeSeen opened;
 WpeSeenIs first_is = WPE_SEEN_UNSURE, shown_is = WPE_SEEN_UNSURE;

 if (wpe_seen_look_fd(t->fd, &opened) == 0)
 {
  first_is = write_mode_verdict(&t->first, &opened);
  shown_is = write_mode_descriptor_is_shown(t, &opened);
 }
 if (first_is == WPE_SEEN_SAME && shown_is == WPE_SEEN_SAME)
  return(0);
 close(t->fd);
 t->fd = -1;
 t->replaced = 1;
 (void)write_mode_name_changed(t, WRITE_NAME_BEFORE_CHANGE);
 t->replaced_unsure = (first_is != WPE_SEEN_OTHER && shown_is != WPE_SEEN_OTHER);
 return(ESTALE);
}

/**
 * write_mode_open_failed - What a failed open says of the name.
 * @t: the target; @err: the errno of the open.
 * Return: 0 when the file can still be changed through its name, else the
 * errno to report (ESTALE with t->replaced when another file holds the
 * name, the open's own errno otherwise).
 *
 * The name is looked at again, never the errno.  A link, a socket or any
 * other file put where the file was is another file under the name:
 * refused with ESTALE and never worked around, the same on every system,
 * whatever each one calls the refusal.  While the name still leads to the
 * file the user was shown, the change goes to the name, whatever this system
 * called the refusal of the open: a file with no read bit whose text is busy
 * because the program runs (ETXTBSY), a full descriptor table (EMFILE) and a
 * device that is not there (ENXIO) all leave a file the owner may still
 * change.  When nothing is at the name the open's errno stands: a closed
 * parent folder is not "another file", and there is nothing to change.
 */
static int write_mode_open_failed(WriteModeTarget *t, int err)
{
 WriteNameNow now = write_mode_name_changed(t, WRITE_NAME_BEFORE_CHANGE);

 if (now == WRITE_NAME_CHANGED)
 {
  t->replaced = 1;
  return(ESTALE);
 }
 if (now == WRITE_NAME_SAME)
  return(0);
 return(err);
}

/**
 * write_mode_target_open - Reach the file the user named, for a change of mode.
 * @path: the name; @t: receives the target.
 * Return: 0, or the errno.
 *
 * @shown: what the user was shown when naming the file (the Attributes
 * dialog's stat), or NULL when nothing was shown.  When given, the file the
 * name leads to must be that file (device and inode): a name that changed
 * hands while the dialog was open is refused before anything is opened.
 * @seen: what the name itself was when it was shown (wpe_write_name_seen),
 * or NULL when not known; it decides only whether the sentence may say a
 * link took the name.
 *
 * A regular file or a folder is opened (never through a link that took the
 * name since lstat) and compared by device and inode with what lstat saw:
 * the mode that is read and the mode that is given are the same file's.  A
 * FIFO, a socket or a device is changed by name, because opening one has
 * effects on others: a tape rewinds when closed, and a FIFO opened for
 * reading, even O_NONBLOCK, counts as a reader, so a writer blocked in its
 * open is released and then killed by SIGPIPE when the descriptor closes.
 * A change of mode must not release or kill another process.  A file this
 * user may neither read nor write, or a folder with no read permission,
 * cannot be opened but its owner may still change it, also by name.  No
 * O_PATH is used: it is Linux's, and fchmod on such a descriptor is
 * refused there.
 */
static int write_mode_target_open(const char *path, const WpeSeen *shown, const WpeNameSeen *seen,
                                  WriteModeTarget *t)
{
 int err;
 WpeSeenIs shown_is;

 t->how = WRITE_MODE_BY_FD;
 t->fd = -1;
 t->replaced = 0;
 t->replaced_kind = 0;
 t->replaced_unsure = 0;
 wpe_seen_forget(&t->after);
 t->shown = shown;
 err = write_mode_name_first(path, t);
 if (err != 0)
  return(err);
 shown_is = (shown == NULL) ? WPE_SEEN_SAME : write_mode_verdict(shown, &t->first);
 if (shown_is != WPE_SEEN_SAME)
 {
  t->replaced = 1;
  t->replaced_unsure = (shown_is == WPE_SEEN_UNSURE);
  t->replaced_kind = write_mode_shown_kind(path, seen);
  return(ESTALE);
 }
 if (wpe_seen_kind(&t->first) != S_IFREG && wpe_seen_kind(&t->first) != S_IFDIR)
 {
  t->how = WRITE_MODE_BY_NAME;
  return(0);
 }
 err = write_mode_open_descriptor(t);
 if (err == 0)
  return(write_mode_check_descriptor(t));
 err = write_mode_open_failed(t, err);
 if (err != 0)
  return(err);
 t->how = WRITE_MODE_BY_NAME;
 return(0);
}

/** write_mode_target_close - Let go of the descriptor a target holds. */
static void write_mode_target_close(WriteModeTarget *t)
{
 if (t->fd >= 0)
  close(t->fd);
 t->fd = -1;
}

/**
 * write_mode_name_still_leads - After a change by name, is it the same file?
 * @t: the target; @err: what the change returned; @when: whether the
 * change has been made.
 * Return: @err, or ESTALE (with t->replaced) when the name leads to another
 * file than the one first looked at, a link included, or to nothing.
 *
 * Nothing is trusted that was done through a name: a file swapped in
 * after the first look is told, not reported as changed.  On a system
 * whose fchmodat acts on a link the swapped file is a link; here too the
 * name no longer leads to what was read.  What the call did to a file
 * that was swapped in cannot be undone; it can only be said.
 */
static int write_mode_name_still_leads(WriteModeTarget *t, int err, WriteNameWhen when)
{
 if (t->how != WRITE_MODE_BY_NAME)
  return(err);
 if (write_mode_name_changed(t, when) == WRITE_NAME_SAME)
  return(err);
 t->replaced = 1;
 return(ESTALE);
}

/**
 * write_mode_refresh_record - Look again at the file whose mode was just changed.
 * @t: the target, still open; @rec: the record to renew, or NULL.
 *
 * A change of mode moves the file's status-change time.  A window that
 * remembers its file (Ctrl-F9 on its script) takes the look again, so the
 * next Save still finds the file it read and does not ask, on a system with
 * no birth time as well.  Through a descriptor the look is of the file held.
 * Through a name the record is the look that was just judged to be the
 * file (t->after), never a third look by name: a file that took the name
 * after that judgement would become the window's own and the next Save
 * would write into it.  A look that fails leaves the record as it was: it
 * then says "not proven" and the next Save asks.
 */
static void write_mode_refresh_record(const WriteModeTarget *t, WpeSeen *rec)
{
 WpeSeen again;

 if (rec == NULL)
  return;
 if (t->how == WRITE_MODE_BY_NAME)
 {
  if (wpe_seen_known(&t->after))
   *rec = t->after;
  return;
 }
 if (wpe_seen_look_fd(t->fd, &again) == 0)
  *rec = again;
}

/** How a name's mode is to be made from the mode the file has now. */
typedef enum {
 WRITE_CHANGE_NINE,  /* the nine permission bits are these; the special bits stay */
 WRITE_CHANGE_ADD,   /* these bits are added to the twelve */
 WRITE_CHANGE_TWELVE /* the twelve bits are these: what a revert puts back, and takes away a setuid the run gave */
} WriteModeChange;

/** write_mode_wanted - The twelve bits a change asks for.  Return: the mode. */
static mode_t write_mode_wanted(WriteModeChange how, mode_t current, mode_t bits)
{
 if (how == WRITE_CHANGE_NINE)
  return((current & WRITE_SPECIAL_BITS) | (bits & WRITE_NINE_BITS));
 if (how == WRITE_CHANGE_TWELVE)
  return(bits & WRITE_TWELVE_BITS);
 return((current & WRITE_TWELVE_BITS) | bits);
}

/**
 * write_mode_change - Change the mode of a file the user named.
 * @path: the name; @shown: the file the user was shown, or NULL;
 * @seen: what the name was then, or NULL (not known);
 * @how and @bits: what to ask for; @k: what was not kept; @refresh: the
 * record of the file that is kept up to date, or NULL.
 * Return: 0, or the errno.
 *
 * The file is opened once; its special bits are read from that open file
 * and the new mode is given to it.  Another file that has taken the name
 * in between never gets the bits or the change: a link put there is not
 * followed, and the caller reads k->replaced.  k->unreached says no call
 * was made at all (the name leads nowhere).
 */
static int write_mode_change(const char *path, const WpeSeen *shown, const WpeNameSeen *seen,
                             WriteModeChange how, mode_t bits, WpeModeKept *k, WpeSeen *refresh)
{
 WriteModeTarget t;
 struct stat now;
 int err, after;

 memset(k, 0, sizeof *k);
 err = write_mode_target_open(path, shown, seen, &t);
 k->replaced = t.replaced;
 k->replaced_kind = t.replaced_kind;
 k->replaced_unsure = t.replaced_unsure;
 if (err != 0)
 {
  k->unreached = !t.replaced;
  return(err);
 }
 err = write_mode_name_still_leads(&t, 0, WRITE_NAME_BEFORE_CHANGE);
 if (err == 0)
  err = write_mode_read(&t, &now);
 if (err == 0)
  err = write_mode_apply(&t, write_mode_wanted(how, now.st_mode, bits), k);
 after = write_mode_name_still_leads(&t, err, WRITE_NAME_AFTER_CHANGE);
 if (err == 0 && after != 0)
  k->changed = 1;
 if (err == 0 && after == 0)
  write_mode_refresh_record(&t, refresh);
 k->replaced = t.replaced;
 k->replaced_kind = t.replaced_kind;
 /* A link that took the place of the file a link leads to did not take the name the user was shown. */
 if (S_ISLNK(t.replaced_kind) && seen != NULL && wpe_seen_known(&seen->seen))
  k->replaced_kind = write_mode_shown_kind(path, seen);
 k->replaced_unsure = t.replaced_unsure;
 write_mode_target_close(&t);
 return(after);
}

/**
 * wpe_write_set_perm - Give a file the user named these permissions.
 * @path: the file or folder; @shown: the record the dialog took of the file
 * it showed the user (wpe_seen_look_name with the link followed), or NULL;
 * @nine: the nine permission bits; @k: receives what was not kept.
 * Return: 0, or the errno when even the nine bits were refused.
 *
 * For the Attributes dialog.  A file the user may write but not read, or a
 * folder with no read permission, still gets its permissions changed, and
 * its setuid, setgid and sticky bits are kept when the system allows it
 * and named when it does not.  The permissions are changed only on the file
 * the dialog showed, however long the dialog stayed open: a file that took
 * its name meanwhile is refused with k->replaced and nothing changed.
 */
int wpe_write_set_perm(const char *path, const WpeSeen *shown, mode_t nine, WpeModeKept *k)
{
 return(wpe_write_set_perm_seen(path, shown, NULL, nine, k));
}

/**
 * wpe_write_set_perm_seen - wpe_write_set_perm for a dialog that also knows
 * what the name was.
 * @seen: wpe_write_name_seen of the name when the dialog opened; NULL, or
 * not known, when there was no dialog.
 *
 * A name the dialog opened on a link shows the file the link leads to.  If
 * that file is replaced while the dialog is open the name is still the same
 * link, and the sentence says another file took it, not that a link did.
 * Not known is the safe default: a link at the name is then never claimed to
 * have taken it, because it may have been a link all along.
 */
int wpe_write_set_perm_seen(const char *path, const WpeSeen *shown, const WpeNameSeen *seen,
                            mode_t nine, WpeModeKept *k)
{
 return(write_mode_change(path, shown, seen, WRITE_CHANGE_NINE, nine, k, NULL));
}

/** wpe_write_put_bits_back - Give the file that was judged the twelve bits it had (we_write.h). */
int wpe_write_put_bits_back(const char *path, const WpeSeen *judged, mode_t twelve, WpeModeKept *k)
{
 return(write_mode_change(path, judged, NULL, WRITE_CHANGE_TWELVE, twelve, k, NULL));
}

/**
 * wpe_write_add_perm - Add permission bits to a file the user named.
 * @path: the file; @add: the bits; @k: receives what was not kept.
 * Return: 0, or the errno.
 *
 * For Ctrl-F9 on a script: the script becomes executable on disk with the
 * special bits it had, as a save of it keeps them, and never through a link
 * that took its name after the call began.  @own is the file the window read
 * (NULL, or not known, when it read none): when another file has since taken
 * the name, the script is not touched and k->replaced says so, exactly as a
 * Save refuses to write into it.  When the mode was changed the record is
 * renewed, because the change moved the file's status-change time and the
 * window's next Save must still find the file it read.
 */
int wpe_write_add_perm(const char *path, WpeFileIdentity *own, mode_t add, WpeModeKept *k)
{
 if (own == NULL || !wpe_seen_known(own))
  return(write_mode_change(path, NULL, NULL, WRITE_CHANGE_ADD, add, k, NULL));
 return(write_mode_change(path, own, NULL, WRITE_CHANGE_ADD, add, k, own));
}

/**
 * wpe_write_bits_words - Name special bits, for a sentence.
 * @out, @n: receive the words; @bits: the special bits.
 *
 * "setgid bit", "setuid and setgid bits", "setuid, setgid and sticky bits".
 */
void wpe_write_bits_words(char *out, size_t n, mode_t bits)
{
 static const struct { mode_t bit; const char *name; } names[] = {
  { S_ISUID, "setuid" }, { S_ISGID, "setgid" }, { S_ISVTX, "sticky" }
 };
 const char *found[3];
 size_t i, count = 0;

 for (i = 0; i < sizeof names / sizeof names[0]; i++)
  if (bits & names[i].bit)
   found[count++] = names[i].name;
 if (count == 0)
  snprintf(out, n, "special bits");
 else if (count == 1)
  snprintf(out, n, "%s bit", found[0]);
 else if (count == 2)
  snprintf(out, n, "%s and %s bits", found[0], found[1]);
 else
  snprintf(out, n, "%s, %s and %s bits", found[0], found[1], found[2]);
}

/**
 * write_user_words - "user alice", or "user 1001" when the system has no name for it.
 * @out, @n: receive the words; @uid: the user.
 */
static void write_user_words(char *out, size_t n, uid_t uid)
{
 const struct passwd *pw = getpwuid(uid);

 if (pw != NULL && pw->pw_name[0] != '\0')
  snprintf(out, n, "user %s", pw->pw_name);
 else
  snprintf(out, n, "user %lu", (unsigned long)uid);
}

/**
 * write_group_words - "group devs", or "group 50" when the system has no name for it.
 * @out, @n: receive the words; @gid: the group.
 */
static void write_group_words(char *out, size_t n, gid_t gid)
{
 const struct group *gr = getgrgid(gid);

 if (gr != NULL && gr->gr_name[0] != '\0')
  snprintf(out, n, "group %s", gr->gr_name);
 else
  snprintf(out, n, "group %lu", (unsigned long)gid);
}

/**
 * write_owners_reason - Why a copy was not given a set-ID bit of its original.
 * @out, @n: receive the words; @o: who owned the copy and who the original.
 *
 * Tells the user who to ask: "the copy belongs to user root, the original
 * to user alice" when a program of another user would otherwise have become
 * the copier's, "the copy belongs to group users, the original to group
 * devs" when only the group differs.
 */
static void write_owners_reason(char *out, size_t n, const WpeModeOwners *o)
{
 char copy[WRITE_WHO_WORDS], src[WRITE_WHO_WORDS];

 if (o->other_owner)
 {
  write_user_words(copy, sizeof copy, o->uid_copy);
  write_user_words(src, sizeof src, o->uid_src);
 }
 else
 {
  write_group_words(copy, sizeof copy, o->gid_copy);
  write_group_words(src, sizeof src, o->gid_src);
 }
 snprintf(out, n, "the copy belongs to %s, the original to %s", copy, src);
}

/**
 * wpe_write_kept_merge - Add what one change of mode did not keep to another's.
 * @to: the record that goes on; @from: the one to add.
 *
 * A copy's set-ID bit dropped on purpose (another owner) and a bit the
 * system refused are two records of one copy; the sentence the user reads
 * names both bits and the first reason.
 */
void wpe_write_kept_merge(WpeModeKept *to, const WpeModeKept *from)
{
 if (from->lost == 0)
  return;
 if (to->lost == 0)
 {
  to->gid = from->gid;
  to->in_group = from->in_group;
 }
 to->lost |= from->lost;
 if (to->err == 0)
  to->err = from->err;
 to->changed |= from->changed;
 if (from->owners.dropped != 0)
  to->owners = from->owners;
}

/**
 * wpe_write_bits_reason - Why a special bit was not kept, in words.
 * @out, @n: receive the words; @k: what the mode owner reported.
 *
 * The same words on every system: a bit left off because the copy has
 * another owner or group than its original says whose they are, and only
 * for the bits it explains; a bit another way lost is explained after it.
 * A setgid bit the user could not have kept because the file's group is not
 * theirs says so (the BSDs refuse it with EPERM, Linux drops it in silence,
 * and both mean this); else the system's own reason; else that the system
 * cleared the bit.
 */
void wpe_write_bits_reason(char *out, size_t n, const WpeModeKept *k)
{
 WpeModeKept rest;
 char first[WPE_PATH_SIZE], more[WPE_PATH_SIZE];

 if (k->owners.dropped != 0)
 {
  rest = *k;
  memset(&rest.owners, 0, sizeof rest.owners);
  rest.lost &= ~k->owners.dropped;
  write_owners_reason(first, sizeof first, &k->owners);
  if (rest.lost == 0)
   snprintf(out, n, "%s", first);
  else
  {
   wpe_write_bits_reason(more, sizeof more, &rest);
   snprintf(out, n, "%s; the rest: %s", first, more);
  }
 }
 else if ((k->lost & S_ISGID) && !k->in_group)
  snprintf(out, n, "this user is not in group %lu", (unsigned long)k->gid);
 else if (k->err != 0)
  snprintf(out, n, "%s", strerror(k->err));
 else
  snprintf(out, n, "the system cleared it");
}

/**
 * wpe_write_create_private - Create a new file in a folder, private to the user.
 * @dirfd: the folder's descriptor, or AT_FDCWD; @name: the new file's name in it;
 * @mode: the permission bits the file is to have when it is complete;
 * @fd: receives the descriptor.
 * Return: 0, or the errno.
 *
 * The file is made with O_EXCL and O_NOFOLLOW, so it is new and a link of
 * that name is never written through, and it has the nine permission bits
 * of @mode before it holds a byte: a private file's copy is never readable
 * by others, not even for a moment.  The setuid, setgid and sticky bits
 * are not set here, because the kernel clears them on the first write;
 * wpe_write_set_special_bits puts them on after the data.  A file that
 * turns out not to be a regular file of ours is closed, removed and
 * refused with EEXIST.
 */
int wpe_write_create_private(int dirfd, const char *name, mode_t mode, int *fd)
{
 struct stat st;
 WriteModeTarget target;
 int made, err;

 made = openat(dirfd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
               WPE_WRITE_COPY_MODE);
 if (made < 0)
  return(errno);
 if (fstat(made, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid())
 {
  close(made);
  unlinkat(dirfd, name, 0);
  return(EEXIST);
 }
 target.how = WRITE_MODE_BY_FD;
 target.fd = made;
 target.name = NULL;
 err = write_mode_set(&target, mode & WRITE_NINE_BITS);
 if (err != 0)
 {
  close(made);
  unlinkat(dirfd, name, 0);
  return(err);
 }
 *fd = made;
 return(0);
}

/**
 * wpe_write_set_special_bits - Put the setuid, setgid and sticky bits on a
 * finished copy.
 * @fd: the copy, whole and not yet closed; @mode: the original's mode;
 * @k: receives the special bits the system did not keep.
 * Return: 0, or the errno of a real failure (a refused special bit is not
 * one: it is in @k).
 *
 * Called after the last write: the kernel clears these bits when a file is
 * written, so setting them earlier would lose them.  A copy of a setgid
 * file is setgid when the system lets this user keep the bit, as 1.5.30a's
 * chmod after the data made it; when it does not, the copy is made without
 * it and the caller says which bit and why.  A mode with no special bit
 * costs no call: the nine bits are already on.
 */
int wpe_write_set_special_bits(int fd, mode_t mode, WpeModeKept *k)
{
 memset(k, 0, sizeof *k);
 if ((mode & WRITE_SPECIAL_BITS) == 0)
  return(0);
 return(wpe_write_set_mode_fd(fd, mode, k));
}

/**
 * wpe_write_sync_before_bits - Make the text of a file reach the disk before
 * its setuid, setgid or sticky bit goes back on.
 * @fd: the file, whose text is complete; @mode: the mode about to be given;
 * @durable: the caller owes the text on disk even with no special bit (a
 * copy that is the only one).
 * Return: 0 (also when nothing is owed, which costs no call), or the errno
 * of the sync that failed.
 *
 * The kernel clears these bits on a write so that a half-written program is
 * not a program.  Putting them back while the text may still be in memory
 * would let a power cut leave a setuid or setgid file with the bits on and
 * the text lost.  A file with no special bit keeps the cost it always had.
 * One call covers both reasons: a file with a bit gets one fsync, which
 * also satisfies @durable.  A caller whose sync fails does not set the
 * bits, and says the write failed.
 */
int wpe_write_sync_before_bits(int fd, mode_t mode, int durable)
{
 if ((mode & WRITE_SPECIAL_BITS) != 0)
 {
  if (wpe_platform_fsync(fd) != 0)
   return(errno);
  return(0);
 }
 if (durable && wpe_platform_fdatasync(fd) != 0)
  return(errno);
 return(0);
}

/**
 * write_bits_mark_lost - Record that special bits could not be put back.
 * @k: receives the record; @bits: the bits; @err: the errno that stopped them.
 *
 * Shared by the save and the restore, so a bit lost on either way is named
 * in the same words (wpe_write_bits_reason): the errno is the system's own
 * reason, never a group, because no read-back was possible.
 */
static void write_bits_mark_lost(WpeModeKept *k, mode_t bits, int err)
{
 memset(k, 0, sizeof *k);
 k->lost = bits & WRITE_SPECIAL_BITS;
 k->err = err;
 k->in_group = 1;
}

/**
 * write_note_unsure - Record special bits a write may have cleared when the
 * file could not be read to find out.
 * @k: receives the record; @bits: the bits; @err: why the file could not be
 * read (no descriptor, or the descriptor would not say).
 *
 * The status row then says the bits "may not have been kept", not that they
 * were lost.
 */
static void write_note_unsure(WpeModeKept *k, mode_t bits, int err)
{
 write_bits_mark_lost(k, bits, err);
 k->unsure = 1;
}

/**
 * write_bits_read_back - Record which special bits a file does not have after
 * a call to put them on failed.
 * @fd: a descriptor of the file; @had: the bits it was to have; @err: the
 * errno of the call that failed; @k: receives the record.
 *
 * The one place a failed give-back is turned into words, for a save and for
 * a restore.  A bit that is on the file is not lost, whatever the call said.
 * A descriptor that will not say what the file has leaves the bits "may not
 * have been kept", the same words as a file that could not be opened at all
 * (a descriptor of -1 fails the same read): never silence, never a flat
 * "lost".
 */
static void write_bits_read_back(int fd, mode_t had, int err, WpeModeKept *k)
{
 struct stat now;
 mode_t special = had & WRITE_SPECIAL_BITS;

 memset(k, 0, sizeof *k);
 if (special == 0)
  return;
 if (fstat(fd, &now) != 0)
 {
  write_note_unsure(k, special, err);
  return;
 }
 if ((special & ~now.st_mode) != 0)
  write_bits_mark_lost(k, special & ~now.st_mode, err);
}

/* --- the backup copy ------------------------------------------------------ */

typedef enum {
 BACKUP_NONE,      /* nothing to back up: no such file, or not a regular file */
 BACKUP_MADE,      /* the .bak holds the file as it is, every byte on disk */
 BACKUP_SKIPPED,   /* it could not be made; the write goes on (backup_err) */
 BACKUP_REPLACED,  /* the name leads to another file than the one the write opened:
                      the save is refused before anything is written */
 BACKUP_STOPPED,   /* it was begun and not finished: the save is refused */
 BACKUP_CHANGED    /* the old text read for the copy is not the text the caller
                      judged held elsewhere: the save is refused, no copy is left */
} BackupResult;

/** The copy flags a write may carry (the bits of the flags argument that
    are not about links). */
#define WRITE_COPY_FLAGS (WPE_WRITE_OLD_TEXT_HELD | WPE_WRITE_BACKUP_WHOLE_NAME | \
                          WPE_WRITE_BACKUP_REQUIRED)

/** The ending of the copy the assistant or a hosted engine keeps of the user's
    text: `t.c` is kept as `t.c.ai-bak`.  A Save's copy always ends in .bak
    (WRITE_SAVE_BAK_SUFFIX), so no name of one is ever a name of the other,
    whatever the file is called.  The one place the ending is spelled. */
#define WRITE_WHOLE_NAME_SUFFIX ".ai-bak"

/**
 * write_backup_suffix - The ending of the assistant's whole-name copy.
 * Return: ".ai-bak", always: not SIMPLE_BACKUP_SUFFIX, which is the user's
 * choice for the copy a Save keeps and could make the two meet.
 */
static const char *write_backup_suffix(void)
{
 return(WRITE_WHOLE_NAME_SUFFIX);
}

/**
 * write_backup_name_whole - `<file>` and the suffix, in @out.
 * Return: 0, or ENAMETOOLONG.
 */
static int write_backup_name_whole(const char *path, char *out, size_t n)
{
 if (wpe_fmt_whole(out, n, "%s%s", path, write_backup_suffix()) != WPE_FMT_OK)
  return(ENAMETOOLONG);
 return(0);
}

/**
 * write_backup_name_own - The editor's own name for the safety copy of a
 * text held elsewhere: in the file's folder, from WPE_OWN_FMT_OLD.
 * Return: 0, or ENAMETOOLONG.
 *
 * The only place that spells it, so the review hides exactly the names this
 * makes and no look-alike.
 */
static int write_backup_name_own(const char *path, char *out, size_t n)
{
 const char *leaf = strrchr(path, '/');
 char name[WPE_PATH_SIZE];
 size_t folder;

 leaf = (leaf != NULL ? leaf + 1 : path);
 folder = (size_t)(leaf - path);
 if (WPE_FMT_WHOLE(name, WPE_OWN_FMT_OLD, (long)getpid(), leaf) != WPE_FMT_OK)
  return(ENAMETOOLONG);
 if (wpe_fmt_whole(out, n, "%.*s%s", (int)folder, path, name) != WPE_FMT_OK)
  return(ENAMETOOLONG);
 return(0);
}

/** The ending of the copy a Save keeps.  The assistant's and the hosted
    engine's copy ends in .ai-bak (WRITE_WHOLE_NAME_SUFFIX), so the two never
    meet. */
#define WRITE_SAVE_BAK_SUFFIX ".bak"

/**
 * write_stem_len - The length of the name a Save's copy is made from.
 * @name: a file's name.
 * Return: the bytes before its last dot, or all of it when it has no dot or
 * is a dot file (t.c is t, Makefile is Makefile, .profile is .profile).
 */
static size_t write_stem_len(const char *name)
{
 const char *dot = strrchr(name, '.');

 return((dot == NULL || dot == name) ? strlen(name) : (size_t)(dot - name));
}

/**
 * write_is_copy_leaf - Is this name a copy a Save or the assistant keeps?
 * @name: a name in the folder.
 */
static int write_is_copy_leaf(const char *name)
{
 size_t len = strlen(name);
 size_t save = strlen(WRITE_SAVE_BAK_SUFFIX), whole = strlen(WRITE_WHOLE_NAME_SUFFIX);

 return((len >= save && strcmp(name + len - save, WRITE_SAVE_BAK_SUFFIX) == 0) ||
        (len >= whole && strcmp(name + len - whole, WRITE_WHOLE_NAME_SUFFIX) == 0));
}

/**
 * write_save_names_collide - Would a Save of this file keep its copy under a
 * name another file's Save makes too?
 * @path: the file.
 * Return: 1 when it must take the joined name (u_c.bak), else 0 (also when the
 * folder cannot be read).
 *
 * Two files whose names are the same up to their last dot (a.c and a.h, README
 * and README.md, Makefile and Makefile.in) would both keep their old text as
 * a.bak, each replacing the other's, so the copy would be a safety net for
 * neither.  A file with no ending beside files that have one keeps the plain
 * name (README keeps README.bak) and the others take the joined one.
 */
static int write_save_names_collide(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("folder");
 WpeReadOutcome ro;
 char folder[WPE_PATH_SIZE];
 const char *leaf = strrchr(path, '/');
 size_t stem;
 struct dirent *e;
 DIR *d;
 int collide = 0, others_have_endings = 1, has_ending;

 leaf = (leaf != NULL ? leaf + 1 : path);
 stem = write_stem_len(leaf);
 has_ending = (stem < strlen(leaf));
 if (WPE_FMT_WHOLE(folder, "%.*s", (int)(leaf - path), path) != WPE_FMT_OK)
  return(0);
 if (leaf == path && WPE_FMT_WHOLE(folder, ".") != WPE_FMT_OK)
  return(0);
 d = wpe_read_folder(folder, &ask, &ro);
 if (d == NULL)
  return(0);
 while ((e = readdir(d)) != NULL)
 {
  if (strcmp(e->d_name, leaf) == 0 || write_is_copy_leaf(e->d_name))
   continue;
  if (write_stem_len(e->d_name) != stem || strncmp(e->d_name, leaf, stem) != 0)
   continue;
  collide = 1;
  if (write_stem_len(e->d_name) == strlen(e->d_name))
   others_have_endings = 0;
 }
 closedir(d);
 return(collide && (has_ending || !others_have_endings));
}
/** How many underscores a joined name may be padded with before a Save gives up. */
#define WRITE_JOINED_PAD_MAX 36

/**
 * write_name_claims - Would a Save of @entry keep its copy under @want?
 * @entry: a name in the folder; @want, @want_len: a copy's name without its ending.
 * Return: 1 when @entry's own Save copy has that name: its stem (t.c keeps
 * t), or its stem, an underscore and its ending followed by underscores (u.c
 * keeps u_c).  A copy itself (a name ending in .bak) claims nothing.
 */
static int write_name_claims(const char *entry, const char *want, size_t want_len)
{
 size_t elen = strlen(entry), stem, ext_len, k;
 const char *dot = strrchr(entry, '.');

 if (write_is_copy_leaf(entry))
  return(0);
 stem = (dot == NULL || dot == entry) ? elen : (size_t)(dot - entry);
 if (stem == want_len && strncmp(entry, want, stem) == 0)
  return(1);
 if (dot == NULL || dot == entry)
  return(0);
 ext_len = elen - stem - 1;
 if (want_len < stem + 1 + ext_len || strncmp(want, entry, stem) != 0 || want[stem] != '_' ||
     strncmp(want + stem + 1, dot + 1, ext_len) != 0)
  return(0);
 for (k = stem + 1 + ext_len; k < want_len; k++)
  if (want[k] != '_')
   return(0);
 return(1);
}

/**
 * write_joined_free - Is no other file of the folder the owner of this copy name?
 * @folder: the folder; @leaf: the file being saved; @want: the copy's name
 * without its ending.
 */
static int write_joined_free(const char *folder, const char *leaf, const char *want)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("folder");
 WpeReadOutcome ro;
 struct dirent *e;
 DIR *d = wpe_read_folder(folder, &ask, &ro);
 int free_name = 1;

 if (d == NULL)
  return(1);
 while (free_name && (e = readdir(d)) != NULL)
  if (strcmp(e->d_name, leaf) != 0 && write_name_claims(e->d_name, want, strlen(want)))
   free_name = 0;
 closedir(d);
 return(free_name);
}

/**
 * write_backup_name_joined - A Save's name for the copy of a file whose stem
 * another file of the folder shares: u.c keeps u_c.bak, u.h keeps u_h.bak.
 * Return: 0, or ENAMETOOLONG (the name does not fit, or all the forms are
 * taken).
 *
 * What the user gets: u.c and u.h each keep their own old text, and a file
 * that is really called u_c.x keeps its own u_c.bak: when another file claims
 * the name the next form, with an underscore more, is used, so a copy is
 * never put over one that is not of this file.  This is the Save's name only:
 * the whole name with .ai-bak (u.c.ai-bak) is the assistant's and the hosted
 * engine's (write_backup_name_whole), and the two sets never meet: a Save's
 * name ends in .bak, the other in .ai-bak.
 */
static int write_backup_name_joined(const char *path, char *out, size_t n)
{
 static const char pad[] = "____________________________________";
 char folder[WPE_PATH_SIZE], want[WPE_NAME_SIZE];
 const char *leaf = strrchr(path, '/');
 const char *dot;
 int k;

 leaf = (leaf != NULL ? leaf + 1 : path);
 dot = strrchr(leaf, '.');
 if (dot == NULL || dot == leaf)
  return(ENAMETOOLONG);
 if (WPE_FMT_WHOLE(folder, "%.*s", (int)(leaf - path), path) != WPE_FMT_OK)
  return(ENAMETOOLONG);
 if (leaf == path && WPE_FMT_WHOLE(folder, ".") != WPE_FMT_OK)
  return(ENAMETOOLONG);
 for (k = 0; k <= WRITE_JOINED_PAD_MAX; k++)
 {
  if (WPE_FMT_WHOLE(want, "%.*s_%s%.*s", (int)(dot - leaf), leaf, dot + 1, k, pad) != WPE_FMT_OK)
   return(ENAMETOOLONG);
  if (!write_joined_free(folder, leaf, want))
   continue;
  if (wpe_fmt_whole(out, n, "%.*s%s%s", (int)(leaf - path), path, want,
                    WRITE_SAVE_BAK_SUFFIX) != WPE_FMT_OK)
   return(ENAMETOOLONG);
  return(0);
 }
 return(ENAMETOOLONG);
}

/**
 * write_backup_name_save - A Save's name for the copy (t.c becomes t.bak, and
 * u.c, which shares its stem with u.h, becomes u_c.bak).
 * Return: 0, ENOMEM or ENAMETOOLONG.
 */
static int write_backup_name_save(const char *path, char *out, size_t n)
{
 char *bak = e_bakfilename((char *)path);
 size_t len;
 int err = 0;

 if (bak == NULL)
  return(ENOMEM);
 len = strlen(bak);
 /* A user's own SIMPLE_BACKUP_SUFFIX names every copy by adding it to the whole
    name, so two files cannot meet; the plain .bak name can. */
 if (len >= strlen(WRITE_WHOLE_NAME_SUFFIX) &&
     strcmp(bak + len - strlen(WRITE_WHOLE_NAME_SUFFIX), WRITE_WHOLE_NAME_SUFFIX) == 0)
 {
  FREE(bak);
  return(WPE_WRITE_BACKUP_SUFFIX_ERR);     /* SIMPLE_BACKUP_SUFFIX is the assistant's ending */
 }
 if (len >= strlen(WRITE_SAVE_BAK_SUFFIX) &&
     strcmp(bak + len - strlen(WRITE_SAVE_BAK_SUFFIX), WRITE_SAVE_BAK_SUFFIX) == 0 &&
     write_save_names_collide(path))
 {
  FREE(bak);
  return(write_backup_name_joined(path, out, n));
 }
 if (wpe_fmt_whole(out, n, "%s", bak) != WPE_FMT_OK)
  err = ENAMETOOLONG;
 FREE(bak);
 return(err);
}

/**
 * wpe_write_assistant_copy_name - The name of the copy the assistant or a hosted
 * engine keeps, which needs no look at the folder.
 * @path: the file; @flags: WPE_WRITE_OLD_TEXT_HELD or WPE_WRITE_BACKUP_WHOLE_NAME;
 * @out, @n: receive the name.
 * Return: 0, ENAMETOOLONG, or EINVAL when the flags name neither copy.
 *
 * The editor's own copy and the `.ai-bak` copy are made from the file's name
 * alone, so the assistant's checkpoint asks this and never reads a folder.
 */
int wpe_write_assistant_copy_name(const char *path, int flags, char *out, size_t n)
{
 int err;

 if (flags & WPE_WRITE_OLD_TEXT_HELD)
  err = write_backup_name_own(path, out, n);
 else if (flags & WPE_WRITE_BACKUP_WHOLE_NAME)
  err = write_backup_name_whole(path, out, n);
 else
  err = EINVAL;
 if (err != 0 && n > 0)
  out[0] = '\0';
 return(err);
}

/**
 * wpe_write_backup_name - See we_write.h.
 */
int wpe_write_backup_name(const char *path, int flags, char *out, size_t n)
{
 int err;

 if (flags & WPE_WRITE_OLD_TEXT_HELD)
  err = write_backup_name_own(path, out, n);
 else if (flags & WPE_WRITE_BACKUP_WHOLE_NAME)
  err = write_backup_name_whole(path, out, n);
 else
  err = write_backup_name_save(path, out, n);
 if (err != 0 && n > 0)
  out[0] = '\0';
 return(err);
}

/**
 * write_bak_is_ours - Is the name still the .bak this write made?
 * @dirfd: the write's held folder, or AT_FDCWD; @bak: the .bak's name;
 * @bak_fd: the descriptor the backup kept; @named: receives lstat of the name.
 * Return: 1 when the name and the descriptor are one regular file, owned by
 * this user, with one link; 0 for anything else, a failed lstat or fstat
 * included.
 *
 * Decides whether a rename may put the .bak over the user's file.  A "no" is
 * never a refusal to restore: the restore then writes the old text back
 * through the file, which needs no name.  Where the answer is unreliable
 * (a mount that reports another owner, a file system with no stable inode
 * numbers) the cost is only that the slower way is taken.
 */
static int write_bak_is_ours(int dirfd, const char *bak, int bak_fd, struct stat *named)
{
 struct stat held;

 if (write_look_in(dirfd, bak, named) != 0 || fstat(bak_fd, &held) != 0)
  return(0);
 if (!S_ISREG(named->st_mode) || named->st_dev != held.st_dev || named->st_ino != held.st_ino)
  return(0);
 return(named->st_uid == geteuid() && named->st_nlink == 1);
}

/**
 * write_held_copy_remove - Take the safety copy of a held text away.
 * @dirfd: the write's held folder, or AT_FDCWD; @bak: its name; @bak_fd: the
 * descriptor that made it; @o: receives bak_path cleared when it is gone.
 *
 * Only the very file the write made is removed (write_bak_is_ours compares the
 * name with the descriptor), so a file another user put at the name since is
 * never deleted.  What the user gets: the safety copy lives only while the
 * write does, and no `.xwpe-old` file is left beside a file the checkpoint
 * can restore.
 */
static void write_held_copy_remove(int dirfd, const char *bak, int bak_fd, WpeWriteOutcome *o)
{
 struct stat named;

 if (bak_fd < 0)
  return;
 if (!write_bak_is_ours(dirfd, bak, bak_fd, &named))
 {
  /* gone (a restore renamed it over the file) is no leftover; another file there stays */
  if (write_look_in(dirfd, bak, &named) != 0 && errno == ENOENT)
   o->bak_path[0] = '\0';
  return;
 }
 if (write_unlink_in(dirfd, bak) == 0)
  o->bak_path[0] = '\0';
}

/**
 * write_chosen_clear_old - Make room for a new file under a name the editor
 * chose (a .bak, an .ASV, an .ESV).
 * @name: the name.
 * Return: 0 when the name is free, EEXIST when something there stays (a
 * link, a pipe, a folder, another user's file), else the errno of the
 * unlink.
 *
 * An old copy that is a regular file of this user is replaced, as the
 * original did; anything else is left alone, so the new file is never made
 * through a link planted at the name and another user's file is never
 * removed by a copy of ours.
 */
static int write_chosen_clear_old_in(int dirfd, const char *name)
{
 struct stat st;

 if (write_look_in(dirfd, name, &st) != 0)
  return(0);
 if (!S_ISREG(st.st_mode) || st.st_uid != geteuid())
  return(EEXIST);
 if (write_unlink_in(dirfd, name) != 0)
  return(errno);
 return(0);
}

/** write_chosen_clear_old - write_chosen_clear_old_in for a name given as a path. */
static int write_chosen_clear_old(const char *name)
{
 return(write_chosen_clear_old_in(AT_FDCWD, name));
}

/**
 * write_backup_clear_old - Make room for a new .bak.
 * @dirfd: the write's held folder, or AT_FDCWD; @bak: the .bak's name; @o:
 * receives backup_err.
 * Return: 0 when the name is free, -1 when something there stays.
 */
static int write_backup_clear_old(int dirfd, const char *bak, WpeWriteOutcome *o)
{
 int err = write_chosen_clear_old_in(dirfd, bak);

 if (err != 0)
 {
  o->backup_err = err;
  return(-1);
 }
 return(0);
}

/**
 * write_backup_source - Open the file to copy, and only if it is the file
 * the write opened.
 * @path: the file's name; @target: fstat of the descriptor the write opened;
 * @src: receives the source; @o: receives backup_err.
 * Return: 0 when @src is open on that very inode; BACKUP_REPLACED when the
 * name is gone or leads to another file; BACKUP_SKIPPED for any other
 * failure (backup_err says why).  Nothing is open unless 0.
 *
 * The name was looked up a moment after the write opened the file, and
 * another user of the folder may have put something else under it by then.
 * The copy that would follow would hold that other file's bytes, and a
 * restore would write them into the user's file.  And the text would go into
 * a file no longer at that name while the status said it was saved, so the
 * save is refused: nothing has been cut yet.  The open does not wait on a
 * pipe somebody put there, and never makes it the terminal.
 */
static int write_backup_source(int dirfd, const char *path, const struct stat *target, int *src,
                               WpeWriteOutcome *o)
{
 struct stat st;
 int result = 0;

 *src = write_open_in(dirfd, path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC, 0);
 if (*src < 0)
 {
  if (errno == ENOENT || errno == ENOTDIR)
   return(BACKUP_REPLACED);
  o->backup_err = errno;
  return(BACKUP_SKIPPED);
 }
 if (fstat(*src, &st) != 0)
 {
  o->backup_err = errno;
  result = BACKUP_SKIPPED;
 }
 else if (!S_ISREG(st.st_mode) || st.st_dev != target->st_dev || st.st_ino != target->st_ino)
  result = BACKUP_REPLACED;
 if (result != 0)
  close(*src);
 return(result);
}

/** How the copy's name is taken: a Save replaces an old regular .bak of the user's (as the original
    did); a whole-name copy and the editor's own safety copy never remove a file they did not make. */
typedef enum {
 COPY_NAMING_SAVE,       /* the Save's name; an old regular file of this user there is replaced */
 COPY_NAMING_NUMBERED,   /* `<file>.bak`, then `<file>.bak.1`, `.2` ...: the first name nothing holds */
 COPY_NAMING_OWN         /* the editor's own name: made with O_EXCL, a file there is never touched */
} CopyNaming;

/** The most numbered names tried for one copy before it is refused. */
#define WRITE_NUMBERED_MAX 1000

/** write_backup_create_new - Make the copy file at @name (in @dirfd, see write_name_in), private, and fail if
    anything is there. */
static int write_backup_create_new(int dirfd, const char *name)
{
 return(write_open_in(dirfd, name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, WPE_WRITE_COPY_MODE));
}

/**
 * write_backup_create_numbered - Make a copy under the first name nothing holds.
 * @bak: in, the whole name; out, the name made; @n: its room; @o: receives backup_err.
 * Return: the descriptor, or -1.
 *
 * What the user gets: a `u.c.bak` of your own (a hand copy, a `cp -b`, an `~` copy) is never
 * removed or replaced by the copy of your text a write keeps: that copy goes to `u.c.bak.1`, or
 * the next free number, and the pane names the one made.  Anything at a name (a file, a folder, a
 * link, even one that leads nowhere) is "held": O_EXCL tells them all apart from a free name.
 */
static int write_backup_create_numbered(int dirfd, char *bak, size_t n, WpeWriteOutcome *o)
{
 char base[WPE_PATH_SIZE];
 size_t len;
 int i, fd;

 if (WPE_FMT_WHOLE(base, "%s", bak) != WPE_FMT_OK)
 {
  o->backup_err = ENAMETOOLONG;
  return(-1);
 }
 /* the number goes before the ending: u.c.ai-bak, u.c.2.ai-bak, u.c.3.ai-bak */
 len = strlen(base);
 if (len >= strlen(WRITE_WHOLE_NAME_SUFFIX) &&
     strcmp(base + len - strlen(WRITE_WHOLE_NAME_SUFFIX), WRITE_WHOLE_NAME_SUFFIX) == 0)
  base[len - strlen(WRITE_WHOLE_NAME_SUFFIX)] = '\0';
 for (i = 0; i < WRITE_NUMBERED_MAX; i++)
 {
  if (i > 0 && wpe_fmt_whole(bak, n, "%s.%d%s", base, i + 1, WRITE_WHOLE_NAME_SUFFIX) != WPE_FMT_OK)
  {
   o->backup_err = ENAMETOOLONG;
   return(-1);
  }
  fd = write_backup_create_new(dirfd, bak);
  if (fd >= 0)
   return(fd);
  if (errno != EEXIST)
  {
   o->backup_err = errno;
   return(-1);
  }
 }
 o->backup_err = EEXIST;
 return(-1);
}

/**
 * write_backup_create - Make the file the copy goes into, by the way its name is taken.
 * @dirfd: the folder held open, or AT_FDCWD; @bak/@n: the name (changed for a numbered copy); @naming:
 * see CopyNaming; @o: receives backup_err.
 * Return: the descriptor, or -1.
 */
static int write_backup_create(int dirfd, char *bak, size_t n, CopyNaming naming, WpeWriteOutcome *o)
{
 int fd;

 if (naming == COPY_NAMING_NUMBERED)
  return(write_backup_create_numbered(dirfd, bak, n, o));
 if (naming == COPY_NAMING_SAVE && write_backup_clear_old(dirfd, bak, o) != 0)
  return(-1);
 fd = write_backup_create_new(dirfd, bak);
 if (fd < 0)
  o->backup_err = errno;
 return(fd);
}

/**
 * write_backup_open - Open the source and create the .bak, private.
 * @dirfd: the folder held open, or AT_FDCWD (write_name_in);
 * @path: the file; @bak/@bak_size: the .bak's name (changed to the name made
 * for a numbered copy); @naming: how the name is taken; @target: fstat of the
 * descriptor the write opened; @src, @dst: receive the descriptors; @o:
 * receives backup_err.
 * Return: BACKUP_REPLACED (the name leads to another file than the one being
 * written), BACKUP_SKIPPED (the source cannot be read, or the .bak cannot be
 * created) or BACKUP_MADE (both are open).
 *
 * The .bak is created with O_EXCL and O_NOFOLLOW, mode 0600, open for reading
 * and writing so the restore can read it through the same descriptor, and
 * takes the file's nine permission bits before it holds any of its text, so a
 * private file's backup is never readable by others, not even for a moment.
 * It is never given the setuid, setgid or sticky bit: a second copy of a
 * program with the old text must not be a program that runs with another
 * user's rights.
 */
static BackupResult write_backup_open(int dirfd, const char *path, char *bak, size_t bak_size,
                                      CopyNaming naming, const struct stat *target, int *src, int *dst,
                                      WpeWriteOutcome *o)
{
 WpeModeKept kept;
 int refused = write_backup_source(dirfd, path, target, src, o);

 if (refused != 0)
  return((BackupResult)refused);
 *dst = write_backup_create(dirfd, bak, bak_size, naming, o);
 if (*dst < 0)
 {
  close(*src);
  return(BACKUP_SKIPPED);
 }
 /* The file's group, then its nine bits, before any data.  When either
    fails the .bak stays narrower than the file (0600, our group) and the
    restore writes it back through the file instead of renaming it into
    place. */
 if (fchown(*dst, (uid_t)-1, target->st_gid) != 0)
  errno = 0;
 (void)wpe_write_set_mode_fd(*dst, target->st_mode & WRITE_NINE_BITS, &kept);
 return(BACKUP_MADE);
}

/** What a write asks of its copy: the flags (WRITE_COPY_FLAGS) and, under
    WPE_WRITE_OLD_TEXT_HELD, the digest the old text must have. */
typedef struct {
 int                   flags;
 const WpeWriteDigest *expected;
 int                   dirfd;    /* the folder the file and its copy are in, held open, or AT_FDCWD */
} WriteCopyPlan;

/** write_copy_is_held - Does this write hold its old text elsewhere? */
static int write_copy_is_held(const WriteCopyPlan *plan)
{
 return((plan->flags & WPE_WRITE_OLD_TEXT_HELD) != 0);
}

/** write_copy_is_required - Must this write be refused when its copy cannot be made? */
static int write_copy_is_required(const WriteCopyPlan *plan)
{
 return((plan->flags & WPE_WRITE_BACKUP_REQUIRED) != 0);
}

/**
 * write_backup_unmade - What a copy that could not be made means for this write.
 * @plan: what the write asked; @r: what the copy did (not MADE); @o: receives
 * the refusal.
 * Return: @r, or STOPPED for a write that needs its copy and could not make it.
 *
 * A Save goes on without its .bak and says so.  A write that holds its old
 * text elsewhere does not need the copy to go on: write_backup_held_unchecked
 * compares the old bytes with the text the caller judged from the file opened,
 * and only a file that cannot be read at all stops it here (nothing is written
 * over an unchecked text).  A write whose caller said the copy is the only file that
 * will hold the old text (WPE_WRITE_BACKUP_REQUIRED) cannot go on either:
 * nothing is written over a text that would then be in no file.
 */
static BackupResult write_backup_unmade(const WriteCopyPlan *plan, BackupResult r,
                                        WpeWriteOutcome *o)
{
 if (r != BACKUP_SKIPPED || !(write_copy_is_held(plan) || write_copy_is_required(plan)))
  return(r);
 o->err = write_error_number(o->backup_err);
 o->backup_stopped = 1;
 o->copy_required_unmade = write_copy_is_required(plan);
 return(BACKUP_STOPPED);
}

/**
 * write_copy_text_refused - Is the text the copy holds another than the one
 * the caller judged held elsewhere?
 * @plan: what the write asked; @sum: the digest of the bytes copied; @bak:
 * the copy's name; @bak_fd: the descriptor that made it; @o: receives
 * old_text_changed and err.
 * Return: 1 when the write is refused (the copy is taken away), else 0.
 *
 * What the user gets: a file that changed between the checkpoint's look and
 * the write is never overwritten on the strength of a text it no longer has.
 */
static int write_copy_text_refused(const WriteCopyPlan *plan, WpeRunHashStream *sum,
                                   const char *bak, int bak_fd, WpeWriteOutcome *o)
{
 char hex[WPE_RUNHASH_HEX];

 if (!write_copy_is_held(plan))
  return(0);
 wpe_runhash_stream_hex(sum, hex);
 if (plan->expected != NULL && plan->expected->known && strcmp(hex, plan->expected->hex) == 0)
  return(0);
 write_held_copy_remove(plan->dirfd, bak, bak_fd, o);
 o->old_text_changed = 1;
 o->err = WPE_WRITE_REPLACED_ERR;
 return(1);
}

/** write_copy_naming - How this write's copy takes its name. */
static CopyNaming write_copy_naming(const WriteCopyPlan *plan)
{
 if (write_copy_is_held(plan))
  return(COPY_NAMING_OWN);
 if (plan->flags & WPE_WRITE_BACKUP_WHOLE_NAME)
  return(COPY_NAMING_NUMBERED);
 return(COPY_NAMING_SAVE);
}

/** write_sum_fd - Add every byte left in a descriptor to a digest.  Return: 0 or the errno of the read. */
static int write_sum_fd(int from, WpeRunHashStream *sum)
{
 char buf[WPE_WRITE_COPY_CHUNK];
 ssize_t got;

 for (;;)
 {
  got = read(from, buf, sizeof buf);
  if (got < 0 && errno == EINTR)
   continue;
  if (got < 0)
   return(errno);
  if (got == 0)
   return(0);
  wpe_runhash_stream_add(sum, buf, (size_t)got);
 }
}

/**
 * write_backup_held_unchecked - A write over a held text that makes no safety copy.
 * @path/@target/@plan/@o: as for write_backup.
 * Return: BACKUP_NONE when the file opened holds the text the caller judged held, so the write
 * goes on with no copy; BACKUP_CHANGED when it holds another text (nothing is written); else the
 * refusal of write_backup_unmade.
 *
 * What the user gets: a write the checkpoint covers does not need the folder to take a new file.  A
 * folder with no write right, a read-only file system or a leftover at the copy's name does not
 * stop a text that is already safe elsewhere from being replaced, as a Save is not stopped; the old
 * text is read once from the file the write opened and compared before anything is cut, so a file
 * that changed since it was judged is still refused.
 */
static BackupResult write_backup_held_unchecked(const char *path, const struct stat *target,
                                                const WriteCopyPlan *plan, WpeWriteOutcome *o)
{
 WpeRunHashStream sum;
 int src, err;
 int refused = write_backup_source(plan->dirfd, path, target, &src, o);

 if (refused != 0)
  return(write_backup_unmade(plan, (BackupResult)refused, o));
 wpe_runhash_stream_begin(&sum);
 err = write_sum_fd(src, &sum);
 close(src);
 if (err != 0)
 {
  o->backup_err = err;
  return(write_backup_unmade(plan, BACKUP_SKIPPED, o));
 }
 if (write_copy_text_refused(plan, &sum, "", -1, o))
  return(BACKUP_CHANGED);
 o->backup_err = 0;
 o->held_no_copy = 1;
 return(BACKUP_NONE);
}

/** write_backup_unnamed - The copy's name cannot be made: a held text goes on unchecked, any other is write_backup_unmade's. */
static BackupResult write_backup_unnamed(const char *path, const struct stat *target,
                                         const WriteCopyPlan *plan, WpeWriteOutcome *o)
{
 if (write_copy_is_held(plan))
  return(write_backup_held_unchecked(path, target, plan, o));
 return(write_backup_unmade(plan, BACKUP_SKIPPED, o));
}

/**
 * write_backup - Copy the file to its .bak before the write truncates it.
 * @path: the file; @target: fstat of the descriptor the write opened, so the
 * copy is of that inode; @plan: the copy's name style and, for a held text,
 * the digest it must have; @bak_fd: receives a descriptor of the .bak, open
 * for reading, or -1 unless the result is BACKUP_MADE; @o: receives
 * bak_path, backup_err and backup_stopped.
 * Return: the BackupResult.
 *
 * Shows no box and asks no question.  The copy counts as made only when
 * every write and the close returned 0: a short .bak put back over the
 * user's file would be the loss the .bak exists to prevent.  A .bak that
 * cannot be created lets the write go on (the status row says so); one
 * that was begun and stopped (a full disk, a size limit, no descriptor left
 * to keep it) refuses the save, because the same disk would refuse the new
 * text and nothing could be put back.  The descriptor is kept so a restore
 * reads the very file made here, never whatever the name leads to later; the
 * caller closes it.
 */
static BackupResult write_backup(const char *path, const struct stat *target,
                                 const WriteCopyPlan *plan, int *bak_fd, WpeWriteOutcome *o)
{
 char bak[WPE_PATH_SIZE];
 WpeRunHashStream sum;
 int src = -1, dst = -1, kept = -1, err;
 BackupResult r;

 *bak_fd = -1;
 err = wpe_write_backup_name(path, plan->flags, bak, sizeof bak);
 if (err != 0)
 {
  o->backup_err = err;
  return(write_backup_unnamed(path, target, plan, o));
 }
 if (strcmp(bak, path) == 0)
  return(BACKUP_NONE);
 r = write_backup_open(plan->dirfd, path, bak, sizeof bak, write_copy_naming(plan), target, &src, &dst, o);
 if (r == BACKUP_SKIPPED && write_copy_is_held(plan))
  return(write_backup_held_unchecked(path, target, plan, o));
 if (r != BACKUP_MADE)
  return(write_backup_unmade(plan, r, o));
 wpe_runhash_stream_begin(&sum);
 err = write_copy_fd_sum(src, dst, NULL, &sum, 0);
 if (err == 0)
 {
  kept = fcntl(dst, F_DUPFD_CLOEXEC, 0);
  if (kept < 0)
   err = errno;
 }
 close(src);
 if (close(dst) != 0 && err == 0)
  err = errno;
 if (err != 0)
 {
  if (kept >= 0)
   close(kept);
  unlinkat(plan->dirfd, write_name_in(plan->dirfd, bak), 0);
  o->err = err;
  o->backup_stopped = 1;
  o->copy_required_unmade = write_copy_is_required(plan);
  return(BACKUP_STOPPED);
 }
 if (write_copy_text_refused(plan, &sum, bak, kept, o))
 {
  close(kept);
  return(BACKUP_CHANGED);
 }
 snprintf(o->bak_path, sizeof o->bak_path, "%s", bak);
 *bak_fd = kept;
 return(BACKUP_MADE);
}

/* --- putting the old content back ----------------------------------------- */

/**
 * write_bits_found_off - Which special bits a file had and no longer has,
 * read from the file itself.
 * @fd: a descriptor of the file, or -1; @had: the bits it had (the nine and
 * the special ones, or 0 when it had no special bit).
 * Return: the special bits of @had that the file does not have now; 0 when
 * it had none, when it still has them all, or when it cannot be read.
 *
 * What a failed write, or a refused call for a bit, tells the user about a
 * program's bits.  It is read back, never inferred: a write that failed
 * before it touched the mode (a refused open, a cut that did not happen)
 * left the bit on, and saying otherwise would be false.
 */
static mode_t write_bits_found_off(int fd, mode_t had)
{
 struct stat now;
 mode_t special = had & WRITE_SPECIAL_BITS;

 if (fd < 0 || special == 0 || fstat(fd, &now) != 0)
  return(0);
 return(special & ~now.st_mode);
}

/**
 * write_back_give_bits - Put the special bits on a file that holds its old
 * text again, and record the ones that could not go.
 * @to: the file; @keep: the mode to give back (the nine bits and the special
 * ones), or 0; @k: receives the bits not put back.
 *
 * The text is synced first, as in a save.  A sync that fails, or a bit the
 * system refuses, leaves the old text on disk and the bit off: the restore
 * itself worked, and the failure box names the bit.
 */
static void write_back_give_bits(int to, mode_t keep, WpeModeKept *k)
{
 int err = wpe_write_sync_before_bits(to, keep, 0);

 if (err == 0)
  err = wpe_write_set_special_bits(to, keep, k);
 if (err == 0)
  return;
 write_bits_read_back(to, keep, err, k);
}

/**
 * write_back_through_fd - Write the .bak's bytes into the very file the
 * failed write went to.
 * @to: a second descriptor of that file, closed here; @from: the descriptor
 * of the .bak the backup made, closed here; @keep: the mode to give back with
 * the text when it has special bits (the nine bits and those), else 0;
 * @restore_kept: receives the special bits that could not be put back.
 * Return: 0, or the errno of what failed.
 *
 * The inode, the links, the owner and the group stay as they are, which a
 * rename could not promise; and no name is looked up again, neither the
 * file's nor the .bak's, so a link or a file put in either place since the
 * write cannot send other content into the user's file.  The failed write
 * cleared the file's setuid and setgid bits; they go back with the text, so
 * a program whose save failed is still the program it was.  A bit the system
 * will not give back is not a reason to fail the restore: the old text is on
 * disk again, and the user is told which bit is not.
 */
static int write_back_through_fd(int to, int from, mode_t keep, WpeModeKept *restore_kept)
{
 int err = 0;

 if (lseek(from, 0, SEEK_SET) < 0 || ftruncate(to, 0) != 0 || lseek(to, 0, SEEK_SET) < 0)
  err = errno;
 if (err == 0)
  err = wpe_write_copy_fd(from, to, NULL);
 if (err == 0)
  write_back_give_bits(to, keep, restore_kept);
 close(from);
 if (close(to) != 0 && err == 0)
  err = errno;
 return(err);
}

/**
 * write_test_swap_bak - Let a second file take the .bak's name.
 * @bak: the .bak's name.
 *
 * Only for the seam swap-bak: what a user who may write the folder
 * could do between the backup and the restore, so the test can show the
 * restore does not trust the name.  Nothing happens when no such file waits.
 */
static void write_test_swap_bak(const char *bak)
{
 char swap[WPE_PATH_SIZE];

 if (WPE_FMT_WHOLE(swap, "%s%s", bak, WPE_WRITE_TEST_SWAP_SUFFIX) == WPE_FMT_OK)
  (void)rename(swap, bak);
}

/** write_close_both - Close two descriptors of a restore, either of which may be -1. */
static void write_close_both(int a, int b)
{
 if (a >= 0)
  close(a);
 if (b >= 0)
  close(b);
}

/**
 * write_restore_by_rename_ok - May the .bak replace the file by rename?
 * @dirfd: the write's held folder, or AT_FDCWD; @path: the file as the user
 * named it; @written: what fstat said of the descriptor the write used.
 * @bak: the .bak's name; @bak_fd: the descriptor the backup kept; @again: the
 * second descriptor of the written file, or -1; @keep: the mode with special
 * bits the restore gives back, or 0.
 * Return: 1 when the name is that very regular file, with one link, ours,
 * not writable by others, has no special bit to give back, and the .bak is
 * still the file the backup made (write_bak_is_ours) with the file's group
 * and mode.
 *
 * A symlinked file, a hard link, another user's file and a shared one would
 * each be broken by a rename: the link replaced, the other names left on the
 * short inode, the owner or the group changed (a group that could read the
 * file would lose it).  A file that had a special bit is not renamed over
 * either: the .bak never has the bits, and the failed write has already
 * cleared them on the file, so only a write back through the file can give
 * them back.
 *
 * The name is compared with @written, a number kept from the write.  Only a
 * descriptor still open on the file stops a file system from giving that
 * number to another file, so with no @again the rename is refused.  The
 * restore then has no descriptor to write the old text back through and
 * fails with EBADF (write_restore); the .bak keeps the old text and the
 * outcome names it.
 */
static int write_restore_by_rename_ok(int dirfd, const char *path, const char *bak, int bak_fd,
                                      const struct stat *written, int again, mode_t keep)
{
 struct stat now, copy;

 if (again < 0)
  return(0);
 if ((keep & WRITE_SPECIAL_BITS) != 0)
  return(0);
 if (write_look_in(dirfd, path, &now) != 0 || !S_ISREG(now.st_mode))
  return(0);
 if (now.st_ino != written->st_ino || now.st_dev != written->st_dev)
  return(0);
 if (now.st_nlink != 1 || now.st_uid != getuid())
  return(0);
 if ((now.st_mode & WPE_WRITE_SHARED_BITS) != 0)
  return(0);
 if (!write_bak_is_ours(dirfd, bak, bak_fd, &copy))
  return(0);
 return(copy.st_gid == now.st_gid && (copy.st_mode & 07777) == (now.st_mode & 07777));
}

/**
 * write_restore - Put the file back as it was after a write failed half way.
 * @dirfd: the write's held folder, or AT_FDCWD: the names below are looked up
 * there; @path: the file; @bak: the .bak made before the write; @bak_fd: the
 * descriptor the backup kept for it, closed here; @written: fstat of the
 * descriptor the write used, or NULL when it could not be taken;
 * @again: a second descriptor of the written file, closed here, or -1;
 * @keep: the mode with special bits to give back with the text, or 0 (the
 * .bak never has them, so a file with one is written back, not renamed over);
 * @restore_kept: receives the special bits a write-back could not put back.
 * Return: 0 when the file holds its old content again, else an errno.
 *
 * The .bak is renamed over the file when that changes nothing but the
 * content and the name still leads to the .bak this write made; otherwise
 * its bytes are written back into the file the write went to, from the
 * descriptor kept, with the special bits the file had.  Both descriptors are
 * closed on every way out.  The seam restore makes this fail with EIO;
 * the seam swap-bak puts another file under the .bak's name first.
 */
static int write_restore(int dirfd, const char *path, const char *bak, int bak_fd,
                         const struct stat *written, int again, mode_t keep,
                         WpeModeKept *restore_kept)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_RESTORE) != 0)
 {
  write_close_both(again, bak_fd);
  return(EIO);
 }
 if (wpe_test_fault_count(WPE_TEST_FAULT_SWAP_BAK) != 0)
  write_test_swap_bak(bak);
 if (written && write_restore_by_rename_ok(dirfd, path, bak, bak_fd, written, again, keep) &&
     write_rename_in(dirfd, bak, path) == 0)
 {
  write_close_both(again, bak_fd);
  return(0);
 }
 if (again < 0)
 {
  write_close_both(-1, bak_fd);
  return(EBADF);
 }
 return(write_back_through_fd(again, bak_fd, keep, restore_kept));
}

/* --- the write ------------------------------------------------------------ */

/**
 * write_keeps_file_ending - Does a write of this range leave out the final
 * line break the file did not have?
 * @f: the window written; @b: its buffer; the range as the write takes it.
 *
 * Only when the option "Keep Final newline" is on and the write is the
 * whole text: a block written to a file, or the part of a file below a
 * mark, is not the file's own end.  So a file read without a final line
 * break is saved without one, and so is a new or an empty file, and
 * `git diff` shows no change to a last line the user did not touch.
 * Return: 1 to leave the final break out when the buffer recorded none.
 */
static int write_keeps_file_ending(FENSTER *f, BUFFER *b, int xa, int ya, int xe, int ye)
{
 int whole = (xa == 0 && ya == 0 && xe >= E_BUFFER_ROW_END(b) && ye >= b->mxlines - 1);

 return(whole && (f->ed->edopt & ED_KEEP_FILE_ENDING) != 0);
}

/** The part of a window's text a write takes: from (xa, ya) to (xe, ye). */
typedef struct {
 int xa, ya, xe, ye;
} WriteRange;

/** What a write puts into the file: a window's rows (@f and @r, @text NULL),
    or a text (@text; @f is then NULL, a text has no window).  The one shape
    both the editor's saves and the assistant's writes take, so a file is
    written one way whoever asked. */
typedef struct {
 FENSTER    *f;
 WriteRange  r;
 const char *text;
 size_t      len;     /* the bytes of @text; a before image may hold NUL bytes */
 WpeWriteDigest *wrote; /* receives the digest of the bytes put into the file (a text
                           source only), or NULL when the caller does not ask */
 WpeByteSum *byte_sum;  /* receives the window's digest of the bytes as they go to the
                           file (rows and text alike), or NULL.  Never read back. */
} WriteSource;

/** How the file's name is opened. */
typedef enum {
 WRITE_OPEN_NAMED,          /* the name the user typed: a link at its end is followed,
                               and one that leads nowhere is made */
 WRITE_OPEN_NAMED_NOFOLLOW, /* a name the caller has already resolved and judged: a
                               link at its end is refused (ELOOP and
                               replaced_by_link, on every system), never followed */
 WRITE_OPEN_NEW,            /* a name the editor chose itself (the autosave, the emergency
                               copy, the post-edit copy): an old copy of ours is removed,
                               anything else there is refused (planted), and the file is
                               made new with O_EXCL and O_NOFOLLOW, never opened existing */
 WRITE_OPEN_NEW_ONLY        /* as WRITE_OPEN_NEW, but nothing at the name is removed: a name
                               that stands is refused (planted) and the caller takes the
                               next one.  The emergency copy, which never replaces another */
} WriteOpenHow;

/** What the write is for. */
typedef enum {
 WRITE_AIM_SAVE,     /* the window's own file: the identity it read must be the file
                        opened, when it is known */
 WRITE_AIM_REPLACE,  /* the file at the name is the file (the assistant's write with no
                        window open on it, a revert): its own special bits are kept */
 WRITE_AIM_COPY      /* another file: it never gets a special bit */
} WriteAimKind;

/** What a write does when its name leads to another file than the window read. */
typedef enum {
 WRITE_REPLACED_AS_COPY,   /* Save As, Block Write, the autosave: a second file, no question */
 WRITE_REPLACED_ASK,       /* a plain Save, first pass: stop, nothing touched, and say the
                              user is to be asked (o->ask_overwrite) */
 WRITE_REPLACED_ACCEPTED,  /* a plain Save, after the user said Yes: write it as a copy */
 WRITE_REPLACED_REFUSE     /* a write with no one to ask: refuse, nothing written */
} WriteReplaced;

/** The policy of one write for a name that leads to another file.  After a
    Yes, @asked is the file the user was asked about: only that one may be
    written, never another that took the name while the box was up. */
typedef struct {
 WriteReplaced   how;
 WpeFileIdentity asked;
} WriteReplacedPolicy;

/** What the write is for, and everything about the file it needs beyond the
    text: @own is the identity of the file the window read (NULL: none known),
    @replaced the policy for another file under the name, @open how the name is
    opened, and, for a revert, @recorded the twelve bits the text is to wear
    again (@has_recorded; the nine go on before the text, the special ones
    after it is on disk). */
typedef struct {
 WriteAimKind          kind;
 const WpeFileIdentity *own;
 WriteReplacedPolicy   replaced;
 WriteOpenHow          open;
 int                   has_recorded;
 mode_t                recorded;
 const WpeWriteExpect *expect;   /* what the caller saw at the name, or NULL: the file
                                    opened must be that file (write_target_expected) */
 int                   dirfd;    /* the open folder the name is in, or AT_FDCWD: the name is a path */
 int                   copy_flags; /* WRITE_COPY_FLAGS: the name of the copy, and whether the old
                                    text is held elsewhere (then expect->old_text is its digest) */
 int                   judge_unseen; /* a window's Save: the file must also be one the window has
                                    seen (write_window_stale), by what it recorded: */
 unsigned long         own_gen;     /* the editor's writes to the file it counted then */
 unsigned long         own_hash;    /* the digest of its bytes then, when its time is coarse */
} WriteAim;

/**
 * write_text_put - Put a text into an open stream.
 * @s: the source (text and length); @fp: the stream.
 * Return: 1 when it did not all go (errno says why, or is 0), else 0.
 *
 * The length is the caller's, so a before image that holds NUL bytes goes
 * back whole.  The digest of the text is taken from the very pieces handed to
 * the stream, so what the caller is told was written is what went to the file
 * and not a second reading of its buffer.  It counts as known (s->wrote) only
 * once every piece went; the caller clears it when the write fails later.
 */
static int write_text_put(const WriteSource *s, FILE *fp)
{
 WpeRunHashStream sum;
 size_t done = 0, piece;

 wpe_runhash_stream_begin(&sum);
 while (done < s->len)
 {
  piece = s->len - done;
  if (piece > WPE_WRITE_COPY_CHUNK)
   piece = WPE_WRITE_COPY_CHUNK;
  if (fwrite(s->text + done, 1, piece, fp) != piece)
   return(1);
  wpe_runhash_stream_add(&sum, s->text + done, piece);
  if (s->byte_sum != NULL)
   wpe_byte_sum_add(s->byte_sum, (const unsigned char *)s->text + done, piece);
  done += piece;
 }
 if (s->wrote != NULL)
 {
  wpe_runhash_stream_hex(&sum, s->wrote->hex);
  s->wrote->known = 1;
 }
 return(0);
}

/**
 * write_source_fill - Put the source into an open stream, whichever it is.
 * @s: the source; @fp: the stream.
 * Return: 1 when the write failed, else 0.
 *
 * A window's rows go through the line-ending owner, in the window's own line
 * style; a text goes as it is.
 */
static int write_source_fill(const WriteSource *s, FILE *fp)
{
 FENSTER *f = s->f;
 BUFFER *b;
 int xa = s->r.xa, ya = s->r.ya, xe = s->r.xe, ye = s->r.ye;

 if (s->text != NULL)
  return(write_text_put(s, fp));
 b = e_window_text(f);
 return(e_eol_write_summed(fp, b, ya, xa, ye, xe, write_keeps_file_ending(f, b, xa, ya, xe, ye),
                           s->byte_sum) != 0);
}

/* What a long write calls itself on the bottom row. */
#define WRITE_WORK_WORDS "Save"
void (*wpe_write_work_begin)(const char *what);
void (*wpe_write_work_end)(void);
int (*wpe_write_work_stop)(void);
int (*wpe_write_work_step)(void);

/**
 * write_source_put - Put the source into an open file, judged, and close it.
 * @s: the source; @fp: the file; @written: receives fstat of the file when it
 * could be taken; @have_written: receives whether it was; @final: receives the
 * owner's look at the descriptor (wpe_seen_look_fd) made after the last byte
 * and the flush, before the close, so the record carries the file's final
 * stamps and its birth time while the descriptor still holds the file.
 * Return: 0, or the errno of the first thing that failed (the bytes, the
 * flush, the stream's error flag, the close).
 */
static int write_source_put(const WriteSource *s, FILE *fp, struct stat *written, int *have_written,
                            WpeSeen *final)
{
 int failed, err;

 if (wpe_write_work_begin != NULL)
  wpe_write_work_begin(WRITE_WORK_WORDS);
 errno = 0;
 failed = write_source_fill(s, fp);
 if (wpe_write_work_end != NULL)
  wpe_write_work_end();
 if (!failed && fflush(fp) != 0)
  failed = 1;
 if (!failed && ferror(fp))
  failed = 1;
 err = failed ? write_error_number(errno) : 0;
 *have_written = (fstat(fileno(fp), written) == 0);
 if (failed || wpe_seen_look_fd(fileno(fp), final) != 0)
  wpe_seen_forget(final);
 if (fclose(fp) != 0 && !failed)
  err = write_error_number(errno);
 return(err);
}

/**
 * write_after_failure - Say how a failed write left the file.
 * @o: the outcome; @dirfd: the write's held folder, or AT_FDCWD; @path: the
 * file; @bk: what the backup did; @bak_fd: the
 * descriptor it kept (closed here), or -1; @written: what the write's
 * descriptor showed; @again: a second descriptor of the file (closed here), or
 * -1; @keep: the mode with special bits the restore gives back, or 0.
 *
 * With a .bak made in this call the file is put back; when that fails too
 * the outcome says so and names the .bak that holds the old content.  With
 * no .bak the file was opened and truncated with nothing to put back, so
 * the outcome says the file may be cut short (restore_err ENOENT, no
 * bak_path).
 */
static void write_after_failure(WpeWriteOutcome *o, int dirfd, const char *path, BackupResult bk,
                                int bak_fd, const struct stat *written, int have_written,
                                int again, mode_t keep)
{
 if (bk != BACKUP_MADE)
 {
  o->file_off = write_bits_found_off(again, keep);
  write_close_both(again, bak_fd);
  o->restore_err = ENOENT;
  return;
 }
 o->restore_err = write_restore(dirfd, path, o->bak_path, bak_fd, have_written ? written : NULL,
                                again, keep, &o->restore_kept);
 if (o->restore_err != 0)
  memset(&o->restore_kept, 0, sizeof o->restore_kept);
}

/* --- the file a write goes to --------------------------------------------- */

/** What a write is for.  A Save overwrites the user's file and gives it back
    the special bits it had; a copy (Block Write, the autosave, the emergency
    save, the print copy, Save As onto another file) is a second file and
    never has them.  REPLACED is a regular file under the window's name
    that is not the one the window read: the write must ask or refuse before
    it touches it. */
typedef enum { WRITE_PURPOSE_SAVE, WRITE_PURPOSE_COPY, WRITE_PURPOSE_REPLACED } WritePurpose;

/**
 * write_purpose_for_target - Is the file this write opened the window's own?
 * @own: the file the window read (FENSTER.file_id), or NULL.
 * @opened: the look at the file the write opened.
 * @created: this write made the file, so nothing was there to be replaced.
 * @unsure: receives 1 when the file is not proven to be the window's, and
 * not proven to be another one either (see wpe_seen_judge); may be NULL.
 * Return: Save when the judge says it is the window's own regular file,
 * Replaced when the window knows its file and this is another or an unproven
 * file that was already there, else copy.
 *
 * The one place that decides it, by identity and never by name: the same
 * folder and name, a hard link to it and a path through a symbolic link all
 * reach one object and one program, which keeps its bits; the same name in
 * another folder is another file, which gets none.  A file made after the
 * window read, which a file system may have given the old inode number,
 * is told from the window's by the judge's stamps, never by the number.
 * Callers pass what they know and never the purpose; no knowledge means a
 * copy, which fails safe.
 * A file this write created is never a replacement: the one the window read
 * is gone, and the save makes it again.  Whatever else holds the name, of
 * any type (a link to /dev/null, a device), is a replacement too, so the
 * window's text is never poured into it unasked.  A FIFO under the name
 * still blocks in open(O_WRONLY) before this is reached, as it always has.
 */
static WritePurpose write_purpose_for_target(const WpeFileIdentity *own, const WpeSeen *opened,
                                             int created, int *unsure)
{
 WpeSeenIs is;

 if (unsure != NULL)
  *unsure = 0;
 if (own == NULL || !own->known)
  return(WRITE_PURPOSE_COPY);
 if (wpe_seen_kind(opened) == S_IFREG)
 {
  is = wpe_seen_judge(own, opened);
  if (is == WPE_SEEN_SAME)
   return(WRITE_PURPOSE_SAVE);
  if (unsure != NULL && is == WPE_SEEN_UNSURE && !created)
   *unsure = 1;
 }
 return(created ? WRITE_PURPOSE_COPY : WRITE_PURPOSE_REPLACED);
}

/** The file a write goes to, as the owner opened it.  The bits it had are
    read from this descriptor before anything is truncated, so they are the
    bits of the very inode that is overwritten and no other. */
typedef struct {
 int         fd;      /* open O_WRONLY|O_CREAT, never O_TRUNC */
 FILE       *fp;      /* fdopen(fd, "w"): the rows go through it, fclose closes fd */
 struct stat st;      /* fstat right after the open */
 WpeSeen     seen;    /* the owner's look at the same descriptor, made with it */
 int         unsure;  /* the file is not proven to be the window's own, and not proven
                         another (write_purpose_for_target) */
 mode_t      before;  /* the twelve bits the inode had, 0 when it is not a regular file
                         or was just made */
 mode_t      keep;    /* the special bits this write gives back: those of @before for a
                         Save, none for a copy */
 WritePurpose purpose; /* what write_purpose_for_target said of this file */
 int         created; /* the name did not exist: this open made the file, so there is
                         nothing to back up */
 int         nine_err; /* errno of the call that gave the file its nine bits before the
                         text (write_mode_before_data), 0 when it worked or none was
                         made: what a copy says when it could not drop a special bit */
 int         durable;  /* the text is the only one (a rescue copy): it is on the disk
                         before the write is said to have worked */
 int         editor_named; /* a copy under a name the editor chose: when it cannot be
                         written whole, the file this open made is taken away again */
} WriteTarget;

/** What the backup left a write holding: what it did, and the descriptor of the
    .bak when it was made (else -1).  Whoever ends the write closes it. */
typedef struct {
 BackupResult result;
 int          fd;
 int          dirfd; /* the folder the file and its copy are in, held open by the write's
                        caller, or AT_FDCWD */
 int          held;  /* the copy is the safety copy of a text held elsewhere: it is taken
                        away once the write is done (write_held_copy_remove) */
} WriteBackup;

/** write_backup_release - Close the .bak's descriptor once nothing can need it. */
static void write_backup_release(WriteBackup *b)
{
 if (b->fd >= 0)
  close(b->fd);
 b->fd = -1;
}

/**
 * write_backup_refuses_save - Did the backup leave a reason not to write?
 * @bk: what the backup did; @o: receives err and replaced.
 * Return: 1 when the save is refused (the backup stopped, or the name leads
 * to another file), 0 when the write goes on.
 *
 * Nothing is cut when this says 1, so the file is as the user had it and the
 * window keeps the text.
 */
static int write_backup_refuses_save(const WriteBackup *bk, WpeWriteOutcome *o)
{
 if (bk->result == BACKUP_REPLACED)
 {
  o->replaced = 1;
  o->err = WPE_WRITE_REPLACED_ERR;
  return(1);
 }
 return(bk->result == BACKUP_STOPPED || bk->result == BACKUP_CHANGED);
}

/**
 * write_target_open_fd - Open the file for writing, and say whether this made it.
 * @path: the file; @created: receives 1 when the name did not exist.
 * Return: the descriptor, or -1 with errno.
 *
 * Looking for the file first, and making it only when it is not there, is
 * what tells a file the user had from one that is new: a new file has no old
 * text to back up, and the save must not leave a .bak of nothing.  The file
 * is made with O_EXCL, so one that appeared in between is opened as the
 * user's file and backed up, not taken for ours.  A name that leads nowhere
 * (a link to a file to be made) cannot be made with O_EXCL and is made
 * without, as before.
 *
 * @how says what a link at the end of the name means.  A name the user typed
 * is followed (NAMED).  A name the caller already resolved and judged
 * (NAMED_NOFOLLOW) is opened with O_NOFOLLOW both times and never takes the
 * dangling-link way: a link found there was put there since, the open fails
 * with the system's own errno, which write_open_failure turns into the one
 * the owner reports for a link, and nothing is created through it.  Such an
 * open also never waits: a pipe with no reader would otherwise hold the
 * editor in open() before the file's type could be looked at, so it is opened
 * O_NONBLOCK, write_target_hold looks at the type from the descriptor, and
 * the flag is cleared on a regular file before any byte is written.
 *
 * @may_create is 0 when the caller looked at a file there: a file removed
 * since is not made again empty, the open fails and the owner says it was
 * removed.
 *
 * @dirfd is the folder @path is a name in (AT_FDCWD when @path is a path): a
 * caller that holds the folder open writes through that descriptor, so a
 * folder swapped for a link meanwhile is not followed.
 */
static int write_target_open_fd(int dirfd, const char *path, WriteOpenHow how, int may_create, int *created)
{
 int follow = (how == WRITE_OPEN_NAMED_NOFOLLOW ? (O_NOFOLLOW | O_NONBLOCK) : 0);
 int flags = O_NOCTTY | O_CLOEXEC | follow;
 int fd = write_open_in(dirfd, path, O_WRONLY | flags, 0);

 *created = 0;
 if (fd >= 0 || errno != ENOENT || !may_create)
  return(fd);
 fd = write_open_in(dirfd, path, O_WRONLY | O_CREAT | O_EXCL | flags, WRITE_NEW_FILE_MODE);
 if (fd >= 0)
 {
  *created = 1;
  return(fd);
 }
 if (errno != EEXIST)
  return(-1);
 fd = write_open_in(dirfd, path, O_WRONLY | flags, 0);
 if (fd >= 0 || errno != ENOENT)
  return(fd);
 if (how == WRITE_OPEN_NAMED_NOFOLLOW)
  return(-1);
 *created = 1;
 return(write_open_in(dirfd, path, O_WRONLY | O_CREAT | O_NOCTTY | O_CLOEXEC, WRITE_NEW_FILE_MODE));
}

/* ---- the text a window has not seen ------------------------------------- */

/* The editor's own writes, counted per file (device and number): a window
   remembers the count it saw when it read or wrote the file, so a write of
   another window of the editor is told from none even when a file system's
   time is too coarse to tell two writes apart.  A full table replaces its
   oldest entry; a count that is lost only makes a window ask more, never
   less. */
#define WRITE_GEN_MAX 64
static struct {
 unsigned long long dev;
 unsigned long long ino;
 unsigned long count;
} write_gen_table[WRITE_GEN_MAX];
static int write_gen_used;
static int write_gen_ring;

/**
 * write_generation - How many writes of the editor this file has had.
 * @s: a look at the file.
 * Return: the count, 0 for a file the editor has not written.
 */
static unsigned long write_generation(const WpeSeen *s)
{
 unsigned long long dev, ino;
 int i;

 if (!wpe_seen_object_key(s, &dev, &ino))
  return(0);
 for (i = 0; i < write_gen_used; i++)
  if (write_gen_table[i].dev == dev && write_gen_table[i].ino == ino)
   return(write_gen_table[i].count);
 return(0);
}

/**
 * write_generation_bump - Count one more write of the editor on this file.
 * @s: a look at the file just written.
 * Return: the new count.
 */
static unsigned long write_generation_bump(const WpeSeen *s)
{
 unsigned long long dev, ino;
 int i;

 if (!wpe_seen_object_key(s, &dev, &ino))
  return(0);
 for (i = 0; i < write_gen_used; i++)
  if (write_gen_table[i].dev == dev && write_gen_table[i].ino == ino)
   return(++write_gen_table[i].count);
 if (write_gen_used < WRITE_GEN_MAX)
  i = write_gen_used++;
 else
 {
  i = write_gen_ring;
  write_gen_ring = (write_gen_ring + 1) % WRITE_GEN_MAX;
 }
 write_gen_table[i].dev = dev;
 write_gen_table[i].ino = ino;
 write_gen_table[i].count = 1;
 return(1);
}

/* The most a file is read to take its digest or to compare it with a window's
   text: a bigger file is taken as changed (the safe answer). */
#define WRITE_COMPARE_MAX (64UL * 1024 * 1024)

/**
 * write_file_hash - A digest of the bytes now in a file.
 * @path: the file.
 * Return: the digest, 0 when the file could not be read (and so, for a caller,
 * "no digest").  Only taken when a file system's time is one second wide.
 */
static unsigned long write_file_hash(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("file to compare", WRITE_COMPARE_MAX);
 WpeReadOutcome ro;
 size_t len;
 WpeByteSum sum;
 char *text = wpe_read_text(path, &ask, &len, &ro);

 if (text == NULL)
  return(0);
 wpe_byte_sum_begin(&sum);
 wpe_byte_sum_add(&sum, (const unsigned char *)text, len);
 free(text);
 return(wpe_byte_sum_value(&sum));
}

/**
 * write_window_know_hash - Take the digest of the file a window knows.
 * @f: the window; @seen: the look at the file it read or wrote.
 *
 * Always taken, so a save compares bytes and not stamps: a file that was only
 * touched is the same, and one a program gave back its size and time is not.
 * A file over WRITE_COMPARE_MAX has no digest (0): a changed stamp asks.
 */
static void write_window_know_hash(FENSTER *f, const WpeSeen *seen)
{
 (void)seen;
 char *path;

 f->file_hash = 0;
 if (f->dirct == NULL || f->datnam == NULL)
  return;
 path = e_mkfilename(f->dirct, f->datnam);
 if (path == NULL)
  return;
 f->file_hash = write_file_hash(path);
 FREE(path);
}

/**
 * wpe_write_window_read_file - A window has read a file: it knows it as it is now.
 * @f: the window; @seen: the owner's look at the file it read.
 */
void wpe_write_window_read_file(FENSTER *f, const WpeSeen *seen)
{
 wpe_write_identity_set(&f->file_id, seen);
 f->file_gen = write_generation(seen);
 f->write_refused = 0;
 write_window_know_hash(f, seen);
}

/**
 * wpe_write_window_took_bytes - A window holds these bytes of a file now.
 * @f: the window; @seen: the read's own look at the file; @bytes, @len: what
 * the read gave, which is what the window shows.
 *
 * What the user gets: after the editor showed a file again in its window (a
 * formatter rewrote it, a change was put back), the next Save asks nothing,
 * and it asks when another program wrote the file since.  The digest is of
 * the bytes read and never of a second look at the name, so a text the window
 * has not shown is never taken for one it has.
 */
void wpe_write_window_took_bytes(FENSTER *f, const WpeSeen *seen, const char *bytes, size_t len)
{
 WpeByteSum sum;

 wpe_write_identity_set(&f->file_id, seen);
 f->file_gen = write_generation(seen);
 f->write_refused = 0;
 wpe_byte_sum_begin(&sum);
 wpe_byte_sum_add(&sum, (const unsigned char *)bytes, len);
 f->file_hash = wpe_byte_sum_value(&sum);
}

/**
 * wpe_write_window_wrote_file - A window has written a file: it knows it so.
 * @f: the window; @written: the look at the file after the text (the
 * outcome's written).
 *
 * The write is counted for every other window that knows the file, which
 * none of them has seen: what a save of theirs would replace is this text.
 */
void wpe_write_window_wrote_file(FENSTER *f, const WpeFileIdentity *written, unsigned long digest)
{
 wpe_write_identity_set(&f->file_id, written);
 f->file_gen = write_generation_bump(written);
 f->write_refused = 0;
 f->file_hash = digest;       /* of the bytes that went out; never read back from the disk */
}

/**
 * wpe_write_window_generation - What a window that recovered a file knows of it.
 * @id: the identity of the file now at its name.
 * Return: the owner's count for that file.
 */
unsigned long wpe_write_window_generation(const WpeFileIdentity *id)
{
 return(write_generation(id));
}

/**
 * write_window_stale - Has the file changed since this window read or wrote it?
 * @f: the window; @now: the look at the file the write opened.
 * Return: 1 when the window did not see the text that is there: the file was
 * not there when the window read it, its size or modification time is not
 * what the window recorded, or another write of the editor's own came after.
 *
 * It makes no difference who wrote it, another program or another window of
 * ours.  The change time is left out: a program that only changes a mode
 * (a build that makes the file executable) has not changed the text.
 */
static int write_window_stale(const WriteAim *aim, const WpeSeen *now, const char *path)
{
 const WpeFileIdentity *own = aim->own;

 if (!own->known)
  return(1);
 if (write_generation(now) != aim->own_gen)
  return(1);
 if (aim->own_hash != 0)
  return(write_file_hash(path) != aim->own_hash);   /* the bytes decide: a file only touched
                                                       is the same, one a program gave back
                                                       its size and time is not */
 return(!wpe_seen_same_text_stamps(own, now));     /* no digest (a file over the compare
                                                       limit): a changed stamp asks */
}

static int write_window_text_is_file(const WriteSource *s, const char *path);

/**
 * write_window_has_not_seen - Would this save replace text the window never saw?
 * @aim: what the write is for; @s: the source (the window's text); @t: the
 * file it opened; @purpose: what the identity alone said; @path: the file's name.
 * Return: 1 when a save of a window's own file finds the file changed under
 * it (see write_window_stale) and its text is not the window's, else 0.
 *
 * What the user gets: a window never writes over what another window or
 * another program wrote since it last read the file; the question the
 * editor already asks for a file replaced on disk is asked.  When the file
 * holds exactly the window's text there is nothing to lose and it is saved.
 */
static int write_window_has_not_seen(const WriteAim *aim, const WriteSource *s, const WriteTarget *t,
                                     WritePurpose purpose, const char *path)
{
 if (!aim->judge_unseen || aim->kind != WRITE_AIM_SAVE || t->created || !S_ISREG(t->st.st_mode))
  return(0);
 if (purpose == WRITE_PURPOSE_SAVE && !write_window_stale(aim, &t->seen, path))
  return(0);
 if (purpose == WRITE_PURPOSE_COPY && (aim->own == NULL || aim->own->known))
  return(0);
 if (purpose == WRITE_PURPOSE_REPLACED)
  return(0);
 return(!write_window_text_is_file(s, path));
}

/**
 * write_aim_purpose - What a write is for, from what it aimed at and what it opened.
 * @aim: what the caller wants; @t: the target, opened and looked at (its
 * seen and created are read, its unsure is set).
 * Return: the purpose.
 *
 * A copy is a copy and a replace is a save of the file at the name, but only
 * a regular file: anything else already there (a device, a pty) is a
 * replacement the write must refuse, as a window's own Save refuses it.  A
 * save of a window's file is decided by the identity the window read
 * (write_purpose_for_target).
 */
static WritePurpose write_aim_purpose(const WriteAim *aim, const WriteSource *s, WriteTarget *t,
                                      const char *path)
{
 WritePurpose purpose;

 t->unsure = 0;
 if (aim->kind == WRITE_AIM_COPY)
  return(WRITE_PURPOSE_COPY);
 if (aim->kind == WRITE_AIM_REPLACE && !t->created && !S_ISREG(t->st.st_mode))
  return(WRITE_PURPOSE_REPLACED);
 if (aim->kind == WRITE_AIM_REPLACE)
  return(WRITE_PURPOSE_SAVE);
 purpose = write_purpose_for_target(aim->own, &t->seen, t->created, &t->unsure);
 if (t->unsure && aim->judge_unseen && aim->kind == WRITE_AIM_SAVE && S_ISREG(t->st.st_mode) &&
     (t->st.st_mode & WRITE_SPECIAL_BITS) == 0 && !write_window_stale(aim, &t->seen, path))
 {
  t->unsure = 0;                 /* same file, same bytes: it was only touched.  A file with a
                                    special bit stays a question: it is not proven to be the
                                    one the window read, and such a bit is never given on a guess */
  purpose = WRITE_PURPOSE_SAVE;
 }
 if (write_window_has_not_seen(aim, s, t, purpose, path))
 {
  t->unsure = 1;
  return(WRITE_PURPOSE_REPLACED);
 }
 return(purpose);
}

/**
 * write_aim_keep - The special bits a write gives back after the text.
 * @aim: what the caller wants; @t: the target, opened.
 * Return: the bits a revert recorded when it has some, else those the file
 * had for a save, else none (a copy never gets one).
 */
static mode_t write_aim_keep(const WriteAim *aim, const WriteTarget *t)
{
 if (aim->has_recorded)
  return(aim->recorded & WRITE_SPECIAL_BITS);
 if (t->purpose == WRITE_PURPOSE_SAVE)
  return(t->before & WRITE_SPECIAL_BITS);
 return(0);
}

/**
 * write_clear_nonblock - Make an opened file wait for the disk again.
 * @fd: the descriptor.
 * Return: 0, or the errno of what failed.
 */
static int write_clear_nonblock(int fd)
{
 int flags = fcntl(fd, F_GETFL);

 if (flags < 0)
  return(errno);
 if (fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) != 0)
  return(errno);
 return(0);
}

/**
 * write_note_not_regular - Record that the file opened is not a regular file.
 * @o: receives not_regular, its kind and whether it is a terminal; @t: the
 * target, opened and fstat'ed.
 *
 * What the user reads is "a pipe", "a socket", "a device" or "a terminal",
 * from the file's own mode and from isatty on the descriptor, never from an
 * errno.
 */
static void write_note_not_regular(WpeWriteOutcome *o, const WriteTarget *t)
{
 o->not_regular = 1;
 o->not_regular_kind = t->st.st_mode & S_IFMT;
 o->not_regular_tty = (o->not_regular_kind == S_IFCHR && isatty(t->fd));
}

/**
 * write_target_expected - Is the file opened the one the caller looked at?
 * @t: the target, opened and not cut; @expect: what the caller saw at the
 * name, or NULL; @o: receives swapped or gained_name.
 * Return: 0 when it is, else the errno the refusal carries.
 *
 * Decided on the opened descriptor, never on the name: the file must be the
 * object the caller saw (wpe_seen_judge: a file that took the old inode number
 * is not it), with no more names than it had, and a name that was free must
 * have been made by this very open.  A file swapped in under the name while
 * the user was being asked, or a hard link made to it, is refused with nothing
 * written; the sentence says so.  A file that cannot be proven the one seen,
 * nor another (o->unsure), is refused as well, and the sentence says it may
 * have been changed.
 */
static int write_target_expected(const WriteTarget *t, const WpeWriteExpect *expect,
                                 WpeWriteOutcome *o)
{
 WpeSeenIs is;

 if (expect == NULL || !expect->judged)
  return(0);
 if (!expect->exists && t->created)
  return(0);
 if (!expect->exists || t->created)
 {
  o->swapped = 1;
  return(WPE_WRITE_REPLACED_ERR);
 }
 is = wpe_seen_judge(&expect->seen, &t->seen);
 if (is != WPE_SEEN_SAME)
 {
  o->swapped = 1;
  o->unsure = (is == WPE_SEEN_UNSURE);
  return(WPE_WRITE_REPLACED_ERR);
 }
 if (t->st.st_nlink > expect->nlink)
 {
  o->gained_name = 1;
  return(WPE_WRITE_REPLACED_ERR);
 }
 return(0);
}

/**
 * write_target_hold - Judge the file just opened, before anything touches it.
 * @t: the target, opened; @aim: what the write is for; @o: receives the
 * refusal.
 * Return: 0 when the write may go on, else the errno the refusal carries.
 *
 * A name the caller resolved and judged (NOFOLLOW) is written only when it is
 * a regular file, decided from the file's own mode: a pipe, a socket, a
 * device or a terminal is refused and named by its kind, never written to.
 * Such a file was opened without waiting; a regular file waits for the disk
 * again from here on.  Then the file must be the one the caller looked at.
 */
static int write_target_hold(const WriteTarget *t, const WriteAim *aim, WpeWriteOutcome *o)
{
 int err;

 if (aim->open == WRITE_OPEN_NAMED_NOFOLLOW)
 {
  if (!S_ISREG(t->st.st_mode))
  {
   write_note_not_regular(o, t);
   return(WPE_WRITE_REPLACED_ERR);
  }
  err = write_clear_nonblock(t->fd);
  if (err != 0)
   return(err);
 }
 return(write_target_expected(t, aim->expect, o));
}

/** write_how_makes_new - Is the file made new, whatever stood at the name? */
static int write_how_makes_new(WriteOpenHow how)
{
 return(how == WRITE_OPEN_NEW || how == WRITE_OPEN_NEW_ONLY);
}

/**
 * write_target_make_new - Make the file under a name the editor chose.
 * @path: the name; @created: receives 1 when it was made; @o: receives
 * planted when something that is not ours holds the name.
 * Return: the descriptor, or -1 with errno.
 *
 * The file is private (0600) when it is made; the window's own nine bits
 * are given to it before its first byte (write_mode_before_data), so the
 * copy of a private file is never readable by others, not even for a moment.
 * What the user gets: the autosave, the emergency copy and the hook's copy
 * never write through a link or into a file somebody else put at their name.
 * An old copy of ours is removed first (write_chosen_clear_old), anything
 * else there is left alone and said, and the new file is made with O_EXCL
 * and O_NOFOLLOW (wpe_write_create_private), so the inode written is one
 * this call created, whatever is put at the name in between.
 */
static int write_target_make_new(const char *path, int *created, WpeWriteOutcome *o,
                                 int replace_old)
{
 int fd = -1, err = 0;

 if (replace_old)
  err = write_chosen_clear_old(path);
 *created = 0;
 if (err == 0)
  err = wpe_write_create_private(AT_FDCWD, path, WPE_WRITE_COPY_MODE, &fd);
 if (err == EEXIST)
  o->planted = 1;
 if (err != 0)
 {
  errno = err;
  return(-1);
 }
 *created = 1;
 return(fd);
}

/**
 * write_target_open - Open the file a write goes to, without cutting it.
 * @path: the file; @aim: what the write is for; @t: receives the target;
 * @o: receives the reason the file was refused, when it is.
 * Return: 0, or the errno of what failed (nothing was truncated).
 *
 * The write clears a file's setuid and setgid bits in the open itself when
 * it truncates, so the bits of the file being saved can only be read before
 * that.  Reading them from this descriptor, and not from a name looked up
 * before or a mode recorded when the window loaded the file, means a bit the
 * user took off since stays off and a file that is new has none to get.
 */
static int write_target_open(const char *path, const WriteSource *s, const WriteAim *aim,
                             WriteTarget *t, WpeWriteOutcome *o)
{
 int err;

 memset(t, 0, sizeof *t);
 if (write_how_makes_new(aim->open))
  t->fd = write_target_make_new(path, &t->created, o, aim->open == WRITE_OPEN_NEW);
 else
  t->fd = write_target_open_fd(aim->dirfd, path, aim->open, !(aim->expect != NULL && aim->expect->judged &&
                                                     aim->expect->exists), &t->created);
 if (t->fd < 0)
  return(errno);
 err = (fstat(t->fd, &t->st) == 0 ? 0 : errno);
 if (err == 0 && wpe_seen_look_fd(t->fd, &t->seen) != 0)
  err = errno;
 if (err == 0)
  err = write_target_hold(t, aim, o);
 if (err == 0 && (t->fp = fdopen(t->fd, "w")) == NULL)
  err = errno;
 if (err != 0)
 {
  close(t->fd);
  return(err);
 }
 if (S_ISREG(t->st.st_mode))
  t->before = t->st.st_mode & WRITE_TWELVE_BITS;
 t->durable = (aim->open == WRITE_OPEN_NEW_ONLY);
 t->editor_named = write_how_makes_new(aim->open);
 t->purpose = write_aim_purpose(aim, s, t, path);
 t->keep = write_aim_keep(aim, t);
 return(0);
}

/**
 * write_open_failure - The one errno a failed open of the file is reported with.
 * @path: the file; @aim: what the write is for; @err: the errno of the open;
 * @o: receives replaced_by_link.
 * Return: ELOOP when the open was one that never follows a link and a link
 * holds the name now (the one value the owner reports for it: set here,
 * never read), the refusal's own value when the file was opened and refused
 * (write_target_hold), else @err (EIO when it left none).
 *
 * The name is looked at again, never the errno: FreeBSD says EMLINK for a
 * link refused by O_NOFOLLOW, NetBSD EFTYPE, Linux ELOOP, and a pipe with no
 * reader or a socket is ENXIO here and something else elsewhere.  The caller
 * reads o->replaced_by_link and o->not_regular, the user sees the same
 * sentence on every system.
 */
static int write_open_failure(const char *path, const WriteAim *aim, int err, WpeWriteOutcome *o)
{
 mode_t kind;

 if (o->not_regular || o->swapped || o->gained_name || o->planted)
  return(err);
 kind = write_name_kind_at(aim->dirfd, write_name_in(aim->dirfd, path));
 if (kind == 0 && aim->expect != NULL && aim->expect->judged && aim->expect->exists)
 {
  o->vanished = 1;
  return(WPE_WRITE_REPLACED_ERR);
 }
 if (aim->open != WRITE_OPEN_NAMED_NOFOLLOW)
  return(write_error_number(err));
 if (kind == S_IFLNK)
 {
  o->replaced_by_link = 1;
  return(ELOOP);
 }
 if (kind != 0 && kind != S_IFREG && kind != S_IFDIR)
 {
  o->not_regular = 1;
  o->not_regular_kind = kind;
  return(WPE_WRITE_REPLACED_ERR);
 }
 return(write_error_number(err));
}

/**
 * write_target_truncate - Cut a regular file to nothing, now that its bits
 * have been read.
 * @t: the target.
 * Return: 0, or the errno of what failed (nothing was written; the stream
 * is still open).
 *
 * Every regular file is cut, whatever its size: a file that grew since it
 * was read would otherwise keep a tail of the old text after the new one.
 * A device or a pipe is not cut, as the open with O_TRUNC never cut it.
 *
 * POSIX makes open with O_TRUNC always mark the file as changed, but
 * ftruncate only when the size changes, and some systems (OpenBSD) keep to
 * that.  A file that was already empty is therefore marked explicitly, so a
 * save moves the file's time as the original's did and the build's
 * up-to-date checks see the save.  A time that cannot be set is not a
 * failed save.
 */
static int write_target_truncate(const WriteTarget *t)
{
 if (!S_ISREG(t->st.st_mode))
  return(0);
 if (ftruncate(t->fd, 0) != 0)
  return(errno);
 if (t->st.st_size == 0)
  (void)futimens(t->fd, NULL);
 return(0);
}

/**
 * write_target_has_special_bits - Did the file have a setuid, setgid or
 * sticky bit when it was opened?
 * @t: the target.
 * Return: 1 when it did.
 */
static int write_target_has_special_bits(const WriteTarget *t)
{
 return((t->before & WRITE_SPECIAL_BITS) != 0);
}

/**
 * write_mode_before_data - Give the file its nine permission bits before it
 * holds any text.
 * @t: the target; @s: the source; @aim: what the write is for.
 *
 * With a window these are the nine bits the window recorded when it loaded
 * the file (the only place that mode is consulted, and only for the nine
 * bits), so an autosave of a private file is private from its first byte.  A
 * revert gives the nine bits it recorded.  A text with no window and no
 * recorded mode changes nothing, except on a file that has a special bit
 * right now: it is given its own nine bits at once, which takes the bit off,
 * so no byte of the text goes into a file that is a program (for root the
 * system would not take it off by itself).  Special bits never come from
 * here: the save puts them back after the text is on disk.  A mode that did
 * not change is not a lost save: the text is written.  The errno of the
 * call is kept in t->nine_err, so a copy that could not drop a special bit
 * can say why.
 */
static void write_mode_before_data(WriteTarget *t, const WriteSource *s, const WriteAim *aim)
{
 WpeModeKept kept;

 if (aim->has_recorded)
  t->nine_err = wpe_write_set_mode_fd(t->fd, aim->recorded & WRITE_NINE_BITS, &kept);
 else if (s->f != NULL && s->f->filemode >= 0)
  t->nine_err = wpe_write_set_mode_fd(t->fd, (mode_t)s->f->filemode & WRITE_NINE_BITS, &kept);
 else if (s->f == NULL && write_target_has_special_bits(t))
  t->nine_err = wpe_write_set_mode_fd(t->fd, t->before & WRITE_NINE_BITS, &kept);
}

/**
 * write_give_back_bits - Put special bits on a file that holds its text.
 * @fd: the file; @keep: the special bits; @k: receives the bits not kept.
 * Return: 0, or the errno of a real failure (a refused bit is in @k).
 *
 * The file keeps the nine permission bits it has now, which are the ones
 * the user's window gave it before the text.
 */
static int write_give_back_bits(int fd, mode_t keep, WpeModeKept *k)
{
 struct stat now;

 if (fstat(fd, &now) != 0)
  return(errno);
 return(wpe_write_set_special_bits(fd, (now.st_mode & WRITE_NINE_BITS) | keep, k));
}

/**
 * write_restore_mode - The mode a restore gives back with the old text.
 * @t: the target.
 * Return: the nine bits the file had and its special bits, or 0 when it had
 * none.
 *
 * A restore undoes a write that failed, for a copy as for a Save: the file
 * is the one the user had, with the bits it had, whatever the write was for.
 */
static mode_t write_restore_mode(const WriteTarget *t)
{
 mode_t special = t->before & WRITE_SPECIAL_BITS;

 if (special == 0)
  return(0);
 return((t->before & WRITE_NINE_BITS) | special);
}

/**
 * write_mode_after_text - The mode the file has now, read from the file.
 * @fd: a descriptor of it, or -1; @written: what fstat showed right after the
 * text, when @have_written; @mode: receives the mode.
 * Return: 1 when the mode could be read, else 0.
 *
 * The one read-back of what a write left on the file: the descriptor when
 * there is one, else the fstat taken after the text.  A report about special
 * bits is made from this and from nothing else.
 */
static int write_mode_after_text(int fd, const struct stat *written, int have_written, mode_t *mode)
{
 struct stat now;

 if (fd >= 0 && fstat(fd, &now) == 0)
 {
  *mode = now.st_mode;
  return(1);
 }
 if (!have_written)
  return(0);
 *mode = written->st_mode;
 return(1);
}

/**
 * write_keep_special_bits - Put the saved file's setuid, setgid and sticky
 * bits back after the text, and record the ones it could not keep.
 * @fd: a descriptor of the saved file, or -1 when none could be made;
 * @fd_err: why there is none; @t: the target, whose @keep are the bits to
 * give back; @written, @have_written: the file as fstat showed it after the
 * text; @k: receives the bits not kept.
 *
 * The write clears these bits, so a setgid program saved by its owner would
 * stop being setgid without a word.  Called after the last byte, on the
 * descriptor of the file written, never on its name: a link put in the
 * name's place cannot be given the bits.  A bit the system refuses, drops
 * or cannot be asked for is recorded for the status row; the text is on
 * disk either way, so this never fails the save.  Whatever failed, the file
 * is read back before anything is said (the descriptor, or without one the
 * fstat taken after the text): a bit that is on the file is not lost, so the
 * user is never told a program stopped being one when it did not.  With
 * nothing to read, the bits are said to be possibly not kept.
 */
static void write_keep_special_bits(int fd, int fd_err, const WriteTarget *t,
                                    const struct stat *written, int have_written, WpeModeKept *k)
{
 int err;
 mode_t mode;

 memset(k, 0, sizeof *k);
 if (t->keep == 0)
  return;
 if (fd < 0)
 {
  err = (fd_err != 0 ? fd_err : EBADF);
  if (!write_mode_after_text(-1, written, have_written, &mode))
   write_note_unsure(k, t->keep, err);
  else if ((t->keep & ~mode) != 0)
   write_bits_mark_lost(k, t->keep & ~mode, err);
  return;
 }
 err = write_give_back_bits(fd, t->keep, k);
 if (err == 0)
  return;
 write_bits_read_back(fd, t->keep, err, k);
}

/**
 * write_read_back_stays - Record the special bits a copy was to drop and
 * still has.
 * @fd: a descriptor of the file written, or -1; @t: the target;
 * @written, @have_written: the file as fstat showed it after the text; @k:
 * receives the bits that stayed and the errno of the call that was to drop
 * them.
 *
 * A copy is never a program: the nine bits it is given before the text take
 * the setuid, setgid and sticky bits of the file it overwrote off.  When that
 * call is refused (a file the user does not own) a bit can stay, and the
 * user is told so.  Said only of bits read from the file after the text.
 */
static void write_read_back_stays(int fd, const WriteTarget *t, const struct stat *written,
                                  int have_written, WpeModeKept *k)
{
 mode_t mode;

 memset(k, 0, sizeof *k);
 if (t->keep != 0 || (t->before & WRITE_SPECIAL_BITS) == 0)
  return;
 if (!write_mode_after_text(fd, written, have_written, &mode))
  return;
 k->lost = (t->before & WRITE_SPECIAL_BITS) & mode;
 if (k->lost == 0)
  return;
 k->err = t->nine_err;
 k->in_group = 1;
}

/* The seam write-other-owner (we_testseam.h): the replaced file looks owned
   by another user, the case a test run by one user cannot make with a real
   file. */

/**
 * write_replaced_refusal - Why the editor will not ask about overwriting this file.
 * @st: fstat of the file that took the window's name.
 * Return: WPE_UNSURE_ASKABLE for a regular file with no setuid, setgid or
 * sticky bit that belongs to the user running the editor, else the reason
 * it is refused: not a regular file, a special bit, or another owner.
 *
 * A file another user owns, one that is a program, and anything that is not
 * a regular file (a device, a link to /dev/null) is never overwritten on a
 * yes typed at a box: the user may not know what it is.  The reason is what
 * the sentence tells a user who is sent to Save As.
 */
static WpeUnsureWhy write_replaced_refusal(const struct stat *st)
{
 uid_t owner = st->st_uid;

 if (!S_ISREG(st->st_mode))
  return(WPE_UNSURE_NOT_REGULAR);
 if (wpe_test_fault_count(WPE_TEST_FAULT_WRITE_OTHER_OWNER) != 0)
  owner = (uid_t)(owner + 1);
 if (st->st_mode & WRITE_SPECIAL_BITS)
  return(WPE_UNSURE_SPECIAL_BITS);
 if (owner != geteuid())
  return(WPE_UNSURE_OTHER_OWNER);
 return(WPE_UNSURE_ASKABLE);
}

/**
 * write_replaced_is_ours - May the editor ask about overwriting this file?
 * @st: fstat of the file that took the window's name.
 * Return: 1 when write_replaced_refusal has no reason, else 0.
 */
static int write_replaced_is_ours(const struct stat *st)
{
 return(write_replaced_refusal(st) == WPE_UNSURE_ASKABLE);
}

/* The seam write-replacement-check-no (we_testseam.h):
   wpe_write_replacement_may_be_asked says no for a file the open then finds
   askable, the disagreement a file changing between the two looks would
   make. */

/** The policy of every write that never asks: a copy is a second file. */
static const WriteReplacedPolicy write_replaced_as_copy = { WRITE_REPLACED_AS_COPY, { 0, 0, 0 } };
/** The policy of a plain Save's first pass: stop and report the file to ask about. */
static const WriteReplacedPolicy write_replaced_ask = { WRITE_REPLACED_ASK, { 0, 0, 0 } };
/** The policy of a write with no one to ask: another file under the name is
    refused, nothing written. */
static const WriteReplacedPolicy write_replaced_refuse = { WRITE_REPLACED_REFUSE, { 0, 0, 0 } };

/**
 * write_replaced_not_asked - Is the file opened other than the one the user said Yes about?
 * @policy: what the caller does about a replaced file; @t: the target, open;
 * @unsure: receives 1 when the file is not proven the asked one but not proven
 * another either.
 * Return: 1 after a Yes (ACCEPTED) when the file opened cannot be proven the
 * file the user was asked about, else 0.
 *
 * Keeps a Yes about one file from writing into another that took the name
 * while the box was up, whatever inode number it was given.
 */
static int write_replaced_not_asked(const WriteReplacedPolicy *policy, const WriteTarget *t,
                                    int *unsure)
{
 WpeSeenIs is;

 *unsure = 0;
 if (policy->how != WRITE_REPLACED_ACCEPTED)
  return(0);
 if (!policy->asked.known)
  return(1);
 is = wpe_seen_judge(&policy->asked, &t->seen);
 *unsure = (is == WPE_SEEN_UNSURE);
 return(is != WPE_SEEN_SAME);
}

/**
 * write_replaced_may_go_on - Decide a write whose name leads to another file
 * than the one the window read.
 * @t: the target, open and not cut; @policy: what the caller does about it;
 * @o: receives the refusal or the request to ask (and, with it, the file
 * asked about).
 * Return: 1 when the write goes on (as a copy: no special bit, and the window
 * takes the new file as its own), 0 when it stops (@o says why).
 *
 * After a Yes only the file the user was asked about is written.  Another
 * file that took the name while the box was up is refused, with Save As as
 * the way out, not asked about again: the user never answers a question
 * about one file with a write into another; the outcome says the name
 * changed while the user was being asked.  A write that cannot ask anybody
 * (the REFUSE policy) refuses at once, nothing written.
 *
 * An editor that saves by renaming (vim, sed -i, git checkout, rsync) gives
 * the name a new file under the window's feet, and the user then sees one
 * question instead of a refusal.  A replacement that is a program, belongs
 * to another user or is not a regular file is refused with Save As as the
 * way out, because the box cannot tell the user what it is.  The question
 * itself is asked by the caller, outside the write, so no signal stays
 * ignored and no range is computed while the box is up.
 */
static int write_replaced_may_go_on(WriteTarget *t, const WriteReplacedPolicy *policy,
                                    WpeWriteOutcome *o)
{
 int asked_unsure;
 int not_asked = write_replaced_not_asked(policy, t, &asked_unsure);

 if (policy->how == WRITE_REPLACED_REFUSE && !S_ISREG(t->st.st_mode))
 {
  write_note_not_regular(o, t);
  o->err = WPE_WRITE_REPLACED_ERR;
  return(0);
 }
 if (not_asked || policy->how == WRITE_REPLACED_REFUSE || !write_replaced_is_ours(&t->st))
 {
  o->other_file = 1;
  o->changed_while_asked = not_asked;
  o->unsure = (t->unsure || asked_unsure);
  if (o->unsure)
   o->unsure_why = write_replaced_refusal(&t->st);
  o->err = WPE_WRITE_REPLACED_ERR;
  return(0);
 }
 if (policy->how == WRITE_REPLACED_ASK)
 {
  o->asked = t->seen;
  o->unsure = t->unsure;
  o->ask_overwrite = 1;
  return(0);
 }
 t->purpose = WRITE_PURPOSE_COPY;
 return(1);
}

/* The seam emergency-save-hangs (we_testseam.h): TEST ONLY.  The emergency
   save blocks after its copy is made and before its first byte, as a save on
   a dead disk would, so a test can prove that a second SIGTERM ends the
   editor.  Without the seam it does nothing. */

/**
 * write_test_emergency_hang - Test hook: block the emergency save here.
 * @aim: what the write is for.
 *
 * Only the copy made while the editor is ending is held, never an autosave
 * or a Save.  A signal that ends the editor still ends it.
 */
static void write_test_emergency_hang(const WriteAim *aim)
{
 static long copies;
 long from = wpe_test_fault_count(WPE_TEST_FAULT_EMERGENCY_SAVE_HANGS);

 if (!write_how_makes_new(aim->open) || from == 0 || !e_emergency_save_running() || ++copies < from)
  return;
 for (;;)
  pause();
}

/** write_test_emergency_slow - Test seam emergency-save-slow: each copy of the emergency save takes its time. */
static void write_test_emergency_slow(const WriteAim *aim)
{
 if (write_how_makes_new(aim->open) && e_emergency_save_running())
  wpe_test_slow(WPE_TEST_FAULT_EMERGENCY_SAVE_SLOW);
}

/**
 * write_test_rescue_no_room - Test seam rescue-no-room: the folder has no room for the emergency copy.
 * @aim: what the write is for.
 * Return: 1 when this write is the emergency copy and the seam is on.
 */
static int write_test_rescue_no_room(const WriteAim *aim)
{
 return(write_how_makes_new(aim->open) && wpe_test_fault_count(WPE_TEST_FAULT_RESCUE_NO_ROOM) > 0 &&
        e_emergency_save_running());
}

/**
 * write_copy_plan_of - What this write asks of its copy.
 * @aim: what the write is for; @plan: receives the copy's flags and the
 * digest the old text must have (NULL when the caller gave none).
 */
static void write_copy_plan_of(const WriteAim *aim, WriteCopyPlan *plan)
{
 plan->flags = aim->copy_flags;
 plan->expected = (aim->expect != NULL ? &aim->expect->old_text : NULL);
 plan->dirfd = aim->dirfd;
}

/**
 * write_run_open - Open the file a write goes to and make it ready for text.
 * @s: the source; @path: the file; @backup: 1 to copy an existing file to its
 * .bak; @aim: what the write is for, which file it is allowed to be and what
 * to do when the name leads to another; @t: receives the target; @bk:
 * receives what the backup did and holds the .bak's descriptor; @o: receives
 * err when it fails.
 * Return: 0 when the file is open, cut to nothing and has its nine
 * permission bits; -1 when not (nothing was written, the old file is as it
 * was, and nothing stays open).
 *
 * The order is the point.  The file is opened first, its bits are read from
 * that descriptor, and only a regular file that was already there is backed
 * up, from the same inode; so a file that cannot be opened leaves no new
 * .bak, a pipe is never opened by the backup, and the .bak is never of a
 * file the save will not overwrite.  The cut comes last, when the old text is
 * safe.
 */
static int write_run_open(const WriteSource *s, const char *path, int backup, const WriteAim *aim,
                          WriteTarget *t, WriteBackup *bk, WpeWriteOutcome *o)
{
 WriteCopyPlan plan;
 int err = write_target_open(path, s, aim, t, o);

 bk->result = BACKUP_NONE;
 bk->fd = -1;
 bk->held = 0;
 bk->dirfd = aim->dirfd;
 write_end_look();                   /* each step is some calls, and each call can take a second */
 if (err != 0)
 {
  o->err = write_open_failure(path, aim, err, o);
  return(-1);
 }
 if (t->purpose == WRITE_PURPOSE_REPLACED && aim->replaced.how != WRITE_REPLACED_AS_COPY &&
     !write_replaced_may_go_on(t, &aim->replaced, o))
 {
  fclose(t->fp);
  return(-1);
 }
 if (backup && !t->created && S_ISREG(t->st.st_mode))
 {
  write_copy_plan_of(aim, &plan);
  bk->held = write_copy_is_held(&plan);
  bk->result = write_backup(path, &t->st, &plan, &bk->fd, o);
 }
 write_end_look();
 if (write_backup_refuses_save(bk, o))
 {
  fclose(t->fp);
  return(-1);
 }
 err = write_target_truncate(t);
 if (err != 0)
 {
  o->err = write_error_number(err);
  if (bk->held)
   write_held_copy_remove(bk->dirfd, o->bak_path, bk->fd, o);
  write_backup_release(bk);
  fclose(t->fp);
  return(-1);
 }
 write_mode_before_data(t, s, aim);
 write_end_look();
 write_test_emergency_hang(aim);
 write_test_emergency_slow(aim);
 return(0);
}

/**
 * write_look_after_text - Record the file as it is once the text is on it.
 * @id: receives the record (WpeWriteOutcome.written); @again: the second
 * descriptor of the written file, or -1; @final: the owner's look at the
 * write's own descriptor after the last byte (write_source_put).
 *
 * What the user gets: the window's next Save finds its own file unchanged.
 * The record is made after the text, the mode and the read-backs, because the
 * write moves the file's status-change time and size; a record made when the
 * file was opened would never match the file as saved, and the second Save
 * would ask (on a system with no birth time) about a file the editor itself
 * just wrote.  It is taken from @again while that descriptor still holds the
 * file, so it includes the mode and the read-backs.  With no @again nothing
 * more was done to the file (no bit is given back without a descriptor), so
 * the look made by the write's own descriptor after the text is the final
 * state, birth time included.  The name is never looked at again: a name
 * swapped meanwhile must not become the window's file.
 */
static void write_look_after_text(WpeFileIdentity *id, int again, const WpeSeen *final)
{
 if (again < 0 || wpe_seen_look_fd(again, id) != 0)
  *id = *final;
 if (id->known && !S_ISREG(wpe_seen_kind(id)))
  wpe_seen_forget(id);
}

/**
 * write_held_copy_settle - After a failed write, take the safety copy of a
 * held text away when the old text is back in the file.
 * @o: the outcome (restore_err says whether the file was put back); @dirfd:
 * the write's held folder, or AT_FDCWD; @copy_id: a descriptor of the copy
 * kept for this, or -1 (closed here).
 *
 * What the user gets: a failed write that put the file back leaves nothing
 * beside it, and one that could not put it back leaves the copy and names it.
 */
static void write_held_copy_settle(WpeWriteOutcome *o, int dirfd, int copy_id)
{
 if (copy_id < 0)
  return;
 if (o->restore_err == 0)
  write_held_copy_remove(dirfd, o->bak_path, copy_id, o);
 close(copy_id);
}

/**
 * write_name_holds_open_file - Does @path name the very file the descriptor @fd holds open?
 * @path: a name; @fd: a descriptor of the file this write made, or -1.
 * Return: 1 when both are one file.
 *
 * A file held open keeps its inode number, so no other file can have it: this holds on a system
 * that gives no birth time too, where the stamps of a file that was written to no longer tell it
 * from another.  The seen-file owner (we_seen.c) answers whether a name and a descriptor held now
 * are one file.
 */
static int write_name_holds_open_file(const char *path, int fd)
{
 struct stat mine, named;

 if (fd < 0 || fstat(fd, &mine) != 0)
  return(0);
 if (lstat(path, &named) != 0)
  return(0);
 return(wpe_seen_same_now(&mine, &named));
}

/**
 * write_failed_copy_is_ours - Is the file at the name of a failed copy the one this write made?
 * @path: its name; @t: the target the write opened; @fd: a descriptor of the file still open, or -1.
 * Return: 1 when it is, and only then may it be removed.
 */
static int write_failed_copy_is_ours(const char *path, const WriteTarget *t, int fd)
{
 WpeFileIdentity made;
 WpeSeen now;

 if (!t->editor_named || !t->created)
  return(0);
 if (write_name_holds_open_file(path, fd))
  return(1);
 wpe_write_identity_set(&made, &t->seen);
 return(wpe_seen_look_name(path, 0, &now) == 0 && wpe_write_identity_is(&made, &now));
}

/**
 * write_failed_copy_remove - A copy the editor named could not be written whole: take the file this
 * write made away.
 * @path: its name; @ours: what write_failed_copy_is_ours said before the descriptor was closed.
 *
 * What the user gets: a rescue copy that failed (no room, a size limit) is never left as an empty
 * or short file that "wpe -r" would offer as the newest text.  Only the very file this write
 * made goes, so a name another process took meanwhile is left alone.
 */
static void write_failed_copy_remove(const char *path, int ours)
{
 if (ours)
  (void)unlink(path);
}

/**
 * write_run_finish - Put the source into the open target, then give a Save's
 * file its special bits back, or put the old content back when it failed.
 * @s: the source; @path: the file; @t: the open target, closed here; @bk:
 * what the backup did and the .bak's descriptor, closed here; @o: receives
 * the outcome.
 *
 * The restore, and the special bits after the text, go through a second
 * descriptor of this same file, never through whatever the name points at by
 * then.  A file that is to get a special bit back is synced first; a sync
 * that fails is a failed save, like a write that fails: the window stays
 * modified and the old content goes back, because bytes that may not have
 * reached the disk must not wear the bits of a program.
 */
static void write_run_finish(const WriteSource *s, const char *path, WriteTarget *t,
                             WriteBackup *bk, WpeWriteOutcome *o)
{
 struct stat written;
 WpeSeen final;
 WpeByteSum sum;
 WriteSource summed = *s;
 int have_written = 0, err, again, again_err, copy_id, ours;

 wpe_byte_sum_begin(&sum);
 if (write_end_watch != NULL && s->text == NULL)
 {
  sum.tick = write_end_tick;          /* the walk of a window's rows looks up for the end */
  sum.tick_arg = write_end_watch;
 }
 summed.byte_sum = &sum;
 again = fcntl(t->fd, F_DUPFD_CLOEXEC, 0);
 again_err = errno;
 copy_id = (bk->held && bk->fd >= 0 ? fcntl(bk->fd, F_DUPFD_CLOEXEC, 0) : -1);
 err = write_source_put(&summed, t->fp, &written, &have_written, &final);
 write_end_look();
 if (err == 0 && again >= 0)
  err = wpe_write_sync_before_bits(again, t->keep, t->durable);
 if (err != 0)
 {
  o->err = write_error_number(err);
  o->wrote.known = 0;
  ours = write_failed_copy_is_ours(path, t, again);
  write_after_failure(o, bk->dirfd, path, bk->result, bk->fd, &written, have_written, again,
                      write_restore_mode(t));
  write_failed_copy_remove(path, ours);
  bk->fd = -1;
  write_held_copy_settle(o, bk->dirfd, copy_id);
  return;
 }
 write_keep_special_bits(again, again_err, t, &written, have_written, &o->file_kept);
 write_read_back_stays(again, t, &written, have_written, &o->file_stays);
 write_look_after_text(&o->written, again, &final);
 /* The digest is of the bytes that went out; a file over the compare limit has
    none, so a changed stamp decides for it. */
 o->byte_sum = (sum.bytes <= WRITE_COMPARE_MAX ? wpe_byte_sum_value(&sum) : 0);
 if (again >= 0)
  close(again);
 if (bk->held)
  write_held_copy_remove(bk->dirfd, o->bak_path, bk->fd, o);
 write_backup_release(bk);
 if (copy_id >= 0)
  close(copy_id);
 o->created = t->created;
 o->status = WPE_WRITE_WRITTEN;
}

/* --- the end of the editor in the middle of a Save ------------------------- */

/* A SIGTERM, a SIGHUP or a lost display gives the editor a few seconds (we_unix.c)
   to end.  A Save of a big file, or onto a slow disk or a stick, can need more,
   and the Save writes the file in place, because only that keeps its links, owner,
   mode and ACLs and works in a folder with no room for a second copy.  A cut in
   place leaves the file short, the .bak with the old text and the new text nowhere.
   So the Save looks up from its work every few rows and in its backup copy: when the
   end has been asked for, the text of every window is written to its rescue copy
   first (the copy is made whole under a temporary name and takes its name in one
   rename, so it is never short itself), a note says which Save is running, and then
   the Save goes on with what is left of the time.  A Save that ends takes the note
   and its own copy away; one that is cut leaves both, and the next start says so.
   On a network folder one call can take a second, or never come back, and no look
   comes in time: a folder that was slow to answer, or that is not on a disk of this
   machine, is written only after the copies were made (write_ahead_of_far), so there
   the end has nothing left to keep. */

/** The folder below the state folder that holds the notes, and the longest note. */
#define WRITE_CUT_SUB       "cut-saves"
#define WRITE_CUT_NOTE_MAX  (2 * WPE_PATH_SIZE + 2)
#define WRITE_CUT_LEAF_MAX  24

/** What the editor told this owner about its end (wpe_write_set_end_hooks). */
static int  (*write_end_asked)(void);
static void (*write_end_keep)(void);

/**
 * wpe_write_set_end_hooks - Name who says that the end was asked for and who keeps the work.
 * @asked: 1 once SIGTERM, SIGHUP or a lost display asked the editor to end;
 * @keep: writes every window with unsaved text to its rescue copy.  NULL for none.
 */
void wpe_write_set_end_hooks(int (*asked)(void), void (*keep)(void))
{
 write_end_asked = asked;
 write_end_keep = keep;
}

/** A folder whose answer took this many milliseconds is slow: some twenty calls of a Save there
    can be longer than the time the end has. */
#define WRITE_SLOW_FOLDER_MS 100

/** Who copies the text of the windows before a write goes to a slow folder (wpe_write_set_ahead_hook). */
static void (*write_ahead)(const FENSTER *f, long ms);

void wpe_write_set_ahead_hook(void (*ahead)(const FENSTER *f, long ms))
{
 write_ahead = ahead;
}

/**
 * write_may_fall_silent - May the folder of @f, which answered after @ms milliseconds, leave the
 * editor waiting inside the write?
 *
 * It may when it was slow, and when the file lies on a mount that is not of this machine's own
 * kinds (a network or FUSE folder): one that answered at once can die before the next call.
 * Where the system has no table of mounts the time alone decides.
 */
static int write_may_fall_silent(const FENSTER *f, long ms)
{
 char path[WPE_PATH_SIZE];

 return(ms >= WRITE_SLOW_FOLDER_MS ||
        (wpe_path_join(path, sizeof path, f->dirct, f->datnam) == 0 && !wpe_seen_path_is_local(path)));
}

/**
 * write_ahead_of_far - The folder of @f answered after @ms milliseconds: if it may fall silent,
 * have the text of every window copied before the write goes there.
 * Return: 1 when it may.
 *
 * What the user gets: whatever the folder does next, and however the editor ends meanwhile,
 * the unsaved text of all windows is on his own disk.
 */
static int write_ahead_of_far(const FENSTER *f, long ms)
{
 if (!write_may_fall_silent(f, ms))
  return(0);
 if (write_ahead != NULL)
  (*write_ahead)(f, ms);
 return(1);
}

/**
 * write_cut_leaf - The name of this editor's note.
 * @leaf: receives the process number; @n: its size.
 * Return: 0, or -1 when it does not fit.
 */
static int write_cut_leaf(char *leaf, size_t n)
{
 return(wpe_fmt_whole(leaf, n, "%ld", (long)getpid()) == WPE_FMT_OK ? 0 : -1);
}

/** What tells whether a folder answers, and whether it is past asking (wpe_write_set_far_hook). */
static int (*write_folder_answers)(const char *folder, int ms);
static int (*write_folder_spent)(const char *folder);

/** Set while the state folder is asked for the note: the end that is already
    asked for must not give up that one wait. */
static int write_asks_for_note;

int wpe_write_asks_for_note(void)
{
 return(write_asks_for_note);
}

/** write_note_folder_answers - Does the state folder, where the note goes, answer? */
static int write_note_folder_answers(void)
{
 char state[WPE_PATH_SIZE];
 int yes;

 if (write_folder_answers == NULL || wpe_write_state_path(state, sizeof state) != 0)
  return(1);                          /* no state folder: the write of the note says so */
 write_asks_for_note = 1;
 yes = (*write_folder_answers)(state, WPE_FAR_ANSWER_MS);
 write_asks_for_note = 0;
 return(yes);
}

/**
 * write_cut_note_make - Leave the note that a Save is running that the end may cut.
 * @w: the watch of the Save; @copy: the rescue copy of its window, "" for none.
 *
 * The note holds the file and its rescue copy ("" when none could be written) as two
 * strings, so a name with any byte but NUL is kept as it is.  It is the user's own
 * file in the state folder, private from its first byte.
 */
static void write_cut_note_make(WriteEndWatch *w, const char *copy)
{
 char file[WPE_PATH_SIZE], leaf[WRITE_CUT_LEAF_MAX], bytes[WRITE_CUT_NOTE_MAX];
 WpeWriteOutcome o;
 size_t a, b;

 if (wpe_path_join(file, sizeof file, w->f->dirct, w->f->datnam) != 0 || write_cut_leaf(leaf, sizeof leaf) != 0)
  return;
 a = strlen(file) + 1;
 b = strlen(copy) + 1;
 if (a + b > sizeof bytes)
  return;
 memcpy(bytes, file, a);
 memcpy(bytes + a, copy, b);
 if (!write_note_folder_answers())
  return;                             /* nobody asked for the note: it is not worth a sleeping editor */
 w->noted = 1;
 if (wpe_write_own_bytes(WPE_OWN_STATE, WRITE_CUT_SUB, leaf, bytes, a + b, &o) != 0)
  return;                             /* no state folder: the end's own report still names the copy */
}

/** write_cut_note_drop - The Save ended: its note goes, and so does its note's folder when empty. */
static void write_cut_note_drop(void)
{
 char leaf[WRITE_CUT_LEAF_MAX];

 if (write_cut_leaf(leaf, sizeof leaf) != 0)
  return;
 wpe_write_own_remove(WPE_OWN_STATE, WRITE_CUT_SUB, leaf);
 wpe_write_own_remove_dir(WPE_OWN_STATE, WRITE_CUT_SUB);
}

/**
 * write_end_notice - Keep the text if the end was asked for, once.
 * @w: the watch of the write that runs.
 *
 * What the user gets: a window's text is in its rescue copy before the end's clock can
 * stop the editor, and so is the text of every other window with unsaved changes.
 */
static void write_end_notice(WriteEndWatch *w)
{
 if (w->kept || write_end_asked == NULL || !(*write_end_asked)())
  return;
 w->kept = 1;
 if (write_end_keep != NULL)
  (*write_end_keep)();
 if (w->path != NULL)
  write_cut_note_make(w, w->f->copies.rescue_path);
}

/**
 * write_end_look - A window's write that is between two of its steps looks up for the end.
 *
 * What the user gets: on a folder where one call takes a second the text is kept after the call
 * in which the end was asked for, not only once the rows are being written.
 */
static void write_end_look(void)
{
 if (write_end_watch != NULL)
  write_end_notice(write_end_watch);
}

/**
 * write_end_slow_disk - Test seam save-slow: spend N milliseconds, as a slow disk does.
 * @w: the watch.  Only a Save is slowed, never a rescue copy: the stand-in is a disk that is
 * slow for the file and quick for the copy.
 */
static void write_end_slow_disk(const WriteEndWatch *w)
{
 if (w->path != NULL)
  wpe_test_slow(WPE_TEST_FAULT_SAVE_SLOW);
}

/**
 * write_end_tick - A long write looks up from its work.
 * @arg: the watch, or NULL for the write that runs.
 */
static void write_end_tick(void *arg)
{
 WriteEndWatch *w = (arg != NULL ? (WriteEndWatch *)arg : write_end_watch);

 if (w == NULL)
  return;
 write_end_slow_disk(w);
 write_end_notice(w);
}

/**
 * write_end_watch_for - Watch a write for the end of the editor.
 * @w: receives the watch; @s: the source; @path: the file; @aim: what it is for.
 * Return: 1 when the write is a window's own text going to a file the user can read (a Save, a
 * Save As, a block or an autosave: the end asks them all to keep the unsaved text first),
 * 0 for any other write (a rescue copy, the assistant's text, the editor's own files).
 */
static int write_end_watch_for(WriteEndWatch *w, const WriteSource *s, const char *path, const WriteAim *aim)
{
 memset(w, 0, sizeof *w);
 if (s->f == NULL || s->text != NULL || e_emergency_save_running())
  return(0);
 w->f = s->f;
 w->path = (aim->kind == WRITE_AIM_SAVE ? path : NULL);
 if (w->path != NULL && w->f->copies.ahead_path[0] != '\0')
  write_cut_note_make(w, w->f->copies.ahead_path);
 return(1);
}

/** write_kept_copy_drop - The file holds the text: the copy @path of it, known as @id, goes. */
static void write_kept_copy_drop(char *path, WpeFileIdentity *id)
{
 if (path[0] == '\0')
  return;
 wpe_write_copy_remove(path, id);
 memset(id, 0, sizeof *id);
 path[0] = '\0';
}

/**
 * write_end_watch_done - The write has returned.
 * @w: its watch; @o: its outcome.
 *
 * A Save that was written takes its rescue copies away, because its file holds the text; any
 * Save that returned has no note left, because the user was told how it ended.  An end asked for
 * in the last step is seen here: what the editor does after a Save can take long on a slow folder.
 */
static void write_end_watch_done(WriteEndWatch *w, const WpeWriteOutcome *o)
{
 write_end_notice(w);
 if (w->path == NULL)
  return;
 if (w->noted)
  write_cut_note_drop();
 if (o->status != WPE_WRITE_WRITTEN)
  return;
 if (w->kept)
  write_kept_copy_drop(w->f->copies.rescue_path, &w->f->copies.rescue);
 write_kept_copy_drop(w->f->copies.ahead_path, &w->f->copies.ahead);
}

/**
 * write_note_take - Take one note that an editor which is gone left in @sub.
 * @sub: the notes' folder below the state folder; @len: receives the note's size.
 * Return: the note's bytes, which the caller frees, the note removed; NULL when
 * there is none.  A note of an editor that still runs is left alone.
 */
static char *write_note_take(const char *sub, size_t *len)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("the notes an ended editor left");
 WpeReadAsk one = WPE_READ_ASK_FOLDER_BOUNDED("a note an ended editor left", WRITE_CUT_NOTE_MAX);
 WpeReadOutcome ro;
 WpeWriteOutcome wo;
 WpeOwnDir d;
 struct dirent *de;
 DIR *dir;
 char path[WPE_PATH_SIZE], *bytes = NULL;
 long pid;
 char *end;

 if (wpe_own_dir(WPE_OWN_STATE, sub, WPE_OWN_LOOK, &d, &wo) != 0)
  return(NULL);
 dir = wpe_read_folder(d.path, &ask, &ro);
 if (dir == NULL)
  return(NULL);
 while (bytes == NULL && (de = readdir(dir)) != NULL)
 {
  pid = strtol(de->d_name, &end, 10);
  if (end == de->d_name || (*end != '\0' && *end != '.') || pid <= 0)
   continue;
  /* This editor has written no note when it takes them, so one under its own
     number was left by an ended editor that had the number before. */
  if (pid != (long)getpid() && wpe_child_process_exists(pid))
   continue;                                  /* its editor runs: it has not ended */
  if (wpe_path_join(path, sizeof path, d.path, de->d_name) != 0)
   continue;
  bytes = wpe_read_text(path, &one, len, &ro);
  wpe_write_own_remove(WPE_OWN_STATE, sub, de->d_name);
 }
 closedir(dir);
 wpe_write_own_remove_dir(WPE_OWN_STATE, sub);
 return(bytes);
}

/**
 * wpe_write_cut_save_take - Take one note of a Save that the end cut.
 * @file, @file_n: receive the file that Save was writing; @copy, @copy_n: its rescue copy
 * ("" when none could be written).
 * Return: 1 for a note, which is removed as it is taken; 0 when there is none.
 *
 * What the user gets: the start after such an end says which file may be short and where its
 * text is.  A note of an editor that still runs (a Save in progress in another window of the
 * desktop) is left alone.
 */
int wpe_write_cut_save_take(char *file, size_t file_n, char *copy, size_t copy_n)
{
 size_t len, a;
 char *bytes;
 int found = 0;

 while (!found && (bytes = write_note_take(WRITE_CUT_SUB, &len)) != NULL)
 {
  a = strnlen(bytes, len) + 1;
  found = (a < len && wpe_fmt_whole(file, file_n, "%s", bytes) == WPE_FMT_OK &&
           wpe_fmt_whole(copy, copy_n, "%s", bytes + a) == WPE_FMT_OK);
  free(bytes);
 }
 return(found);
}

/* --- the rescue copies that could not stand beside their files -------------- */

/** The folders below the state folder for those copies, one an editor, and for the notes of them. */
#define WRITE_RESCUE_SUB      "rescue"
#define WRITE_RESCUE_NOTE_SUB "rescue-notes"
#define WRITE_RESCUE_SUB_MAX  48

/** How many folders of one process number are tried. */
#define WRITE_RESCUE_FOLDERS_MAX 10000

/* The name of the folder this editor made for its copies and of its note: the
   process number, or "number.N" when an editor that had the number before (or
   has it in another container) left one.  "" until a folder is made. */
static char write_rescue_leaf[WRITE_CUT_LEAF_MAX];

/** write_rescue_sub - This editor's folder for its rescue copies, below the state folder. */
static int write_rescue_sub(char *sub, size_t n)
{
 if (write_rescue_leaf[0] == '\0')
  return(-1);
 return(wpe_fmt_whole(sub, n, "%s/%s", WRITE_RESCUE_SUB, write_rescue_leaf) == WPE_FMT_OK ? 0 : -1);
}

/** write_rescue_leaf_nr - The @k-th name a folder of this process number may have. */
static int write_rescue_leaf_nr(char *leaf, size_t n, int k)
{
 int fit = (k == 1 ? wpe_fmt_whole(leaf, n, "%ld", (long)getpid())
                   : wpe_fmt_whole(leaf, n, "%ld.%d", (long)getpid(), k));

 return(fit == WPE_FMT_OK ? 0 : -1);
}

/**
 * write_rescue_claim_unnumbered - With every numbered name taken, a folder
 * under a name the system makes up, "number.XXXXXX".
 * @top: the folder of all rescue copies, judged.
 * Return: 0 with write_rescue_leaf set, else -1.
 */
static int write_rescue_claim_unnumbered(const WpeOwnDir *top)
{
 char leaf[WRITE_CUT_LEAF_MAX], path[WPE_PATH_SIZE];

 if (WPE_FMT_WHOLE(leaf, "%ld.XXXXXX", (long)getpid()) != WPE_FMT_OK ||
     wpe_path_join(path, sizeof path, top->path, leaf) != 0 || mkdtemp(path) == NULL)
  return(-1);
 return(WPE_FMT_WHOLE(write_rescue_leaf, "%s", strrchr(path, '/') + 1) == WPE_FMT_OK ? 0 : -1);
}

/**
 * write_rescue_claim - Make a folder for the copies that no editor had before.
 * @top: the folder of all rescue copies, judged.
 * Return: 0 with write_rescue_leaf set, else -1.
 *
 * What the user gets: the list of where the copies came from is always the list
 * of the copies beside it, also when two editors had the same process number,
 * and no number of folders kept from before leaves the text without one.
 */
static int write_rescue_claim(const WpeOwnDir *top)
{
 char leaf[WRITE_CUT_LEAF_MAX], path[WPE_PATH_SIZE];
 int k;

 for (k = 1; k <= WRITE_RESCUE_FOLDERS_MAX; k++)
 {
  if (write_rescue_leaf_nr(leaf, sizeof leaf, k) != 0 ||
      wpe_path_join(path, sizeof path, top->path, leaf) != 0)
   return(-1);
  if (mkdir(path, S_IRWXU) == 0)
   return(WPE_FMT_WHOLE(write_rescue_leaf, "%s", leaf) == WPE_FMT_OK ? 0 : -1);
  if (errno != EEXIST)
   return(-1);
 }
 return(write_rescue_claim_unnumbered(top));
}

int wpe_write_rescue_dir(WpeOwnDir *d)
{
 char sub[WRITE_RESCUE_SUB_MAX];
 WpeOwnDir top, made;
 WpeWriteOutcome o;

 d->path[0] = '\0';
 if (wpe_own_dir(WPE_OWN_STATE, WRITE_RESCUE_SUB, WPE_OWN_MAKE, &top, &o) != 0 ||
     write_rescue_claim(&top) != 0 || write_rescue_sub(sub, sizeof sub) != 0 ||
     wpe_own_dir(WPE_OWN_STATE, sub, WPE_OWN_LOOK, &made, &o) != 0)
  return(-1);
 *d = made;
 return(0);
}

void wpe_write_rescue_private(const char *path)
{
 WpeModeKept kept;

 memset(&kept, 0, sizeof kept);
 (void)wpe_write_set_perm(path, NULL, S_IRUSR | S_IWUSR, &kept);   /* refused: the folder is this user's alone */
}

void wpe_write_rescue_list(const char *text, size_t len)
{
 char sub[WRITE_RESCUE_SUB_MAX];
 WpeWriteOutcome o;

 if (write_rescue_sub(sub, sizeof sub) != 0)
  return;
 if (wpe_write_own_bytes(WPE_OWN_STATE, sub, WPE_RESCUE_LIST, text, len, &o) != 0)
  return;                             /* the copies are there without their list */
}

void wpe_write_rescue_note(const char *folder)
{
 WpeWriteOutcome o;

 if (write_rescue_leaf[0] == '\0')
  return;
 if (wpe_write_own_bytes(WPE_OWN_STATE, WRITE_RESCUE_NOTE_SUB, write_rescue_leaf, folder,
                         strlen(folder) + 1, &o) != 0)
  return;                             /* the end's own report still names each copy */
}

void wpe_write_rescue_undo(void)
{
 char sub[WRITE_RESCUE_SUB_MAX];

 if (write_rescue_sub(sub, sizeof sub) != 0)
  return;
 wpe_write_own_remove(WPE_OWN_STATE, WRITE_RESCUE_NOTE_SUB, write_rescue_leaf);
 wpe_write_own_remove_dir(WPE_OWN_STATE, WRITE_RESCUE_NOTE_SUB);
 wpe_write_own_remove(WPE_OWN_STATE, sub, WPE_RESCUE_LIST);
 wpe_write_own_remove_dir(WPE_OWN_STATE, sub);
 write_rescue_leaf[0] = '\0';         /* the next copies take a folder that is theirs again */
}

/** write_folder_holds_a_file - Is there a copy in @folder, not only the list of them? */
static int write_folder_holds_a_file(const char *folder)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("the rescue copies of an ended editor");
 WpeReadOutcome ro;
 struct dirent *de;
 DIR *dir = wpe_read_folder(folder, &ask, &ro);
 int holds = 0;

 if (dir == NULL)
  return(0);
 while (!holds && (de = readdir(dir)) != NULL)
  holds = (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0 &&
           strcmp(de->d_name, WPE_RESCUE_LIST) != 0);
 closedir(dir);
 return(holds);
}

int wpe_write_rescue_take(char *folder, size_t n)
{
 size_t len;
 char *bytes;
 int found = 0;

 while (!found && (bytes = write_note_take(WRITE_RESCUE_NOTE_SUB, &len)) != NULL)
 {
  found = (strnlen(bytes, len) < len && wpe_fmt_whole(folder, n, "%s", bytes) == WPE_FMT_OK &&
           write_folder_holds_a_file(folder));
  free(bytes);
 }
 return(found);
}

int wpe_write_rescue_sentence(char *out, size_t n, const char *folder)
{
 (void)wpe_fmt_shown(out, n, "An editor that ended could not write beside your files.\n"
                     "Your unsaved text is in: %s\nStart there with -r to open it.\n"
                     "%s there says where each copy came from.", folder, WPE_RESCUE_LIST);
 return(0);
}

/**
 * wpe_write_cut_save_sentence - What the start says of a Save the end cut.
 * @out, @n: receive it; @file, @copy: as wpe_write_cut_save_take gave them.
 * Return: 0, or -1 when it does not fit.
 */
int wpe_write_cut_save_sentence(char *out, size_t n, const char *file, const char *copy)
{
 if (copy[0] != '\0')
  (void)wpe_fmt_shown(out, n, "The last Save did not end: the file may be cut short.\n"
                      "File: %s\nYour text is in: %s\nStart with -r to open it.", file, copy);
 else
  (void)wpe_fmt_shown(out, n, "The last Save did not end: the file may be cut short, and no copy\n"
                      "of your text could be written.\nFile: %s\nIts backup holds the text from "
                      "before that Save.", file);
 return(0);
}

/**
 * write_target_is_kept_copy - Did the caller say this name holds a copy it kept?
 * @aim: what the write is for.
 * Return: 1 when expect says so.
 *
 * What the user gets: the copy of their own text that a run kept beside a
 * file is never overwritten by the assistant, so the text it holds cannot be
 * lost to a write that names the copy itself.  The caller's record knows
 * which names are kept copies; the owner only refuses what it is told.
 */
static int write_target_is_kept_copy(const WriteAim *aim)
{
 return(aim->expect != NULL && aim->expect->target_is_kept_copy);
}

/**
 * write_run - Write a source (a window's rows or a text) to a path, judged.
 * @s: the source; @path: the file; @backup: 1 to copy an existing file to its
 * .bak first; @aim: what the write is for (a save of the window's file, which
 * gets its special bits back; a replace of the file at the name, which
 * does too; or a copy, which gets none), how the name is opened and what to do
 * when it now leads to another file; @o: receives the outcome.
 *
 * The one place the editor's text reaches a user's file, whoever asked: the
 * window's Save, a block, and the assistant's writes.  A write that fails
 * after the file was opened puts the old content back (write_restore) when a
 * .bak was made, and the outcome says what could not be done.
 */
static void write_run(const WriteSource *s, const char *path, int backup, const WriteAim *aim,
                      WpeWriteOutcome *o)
{
 WriteBackup bk;
 WriteTarget t;
 WriteEndWatch watch, *outer = write_end_watch;
 int watched;

 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 write_set_path(o, path);
 /* The window is closed to writing, not its text: a copy of it, say of Messages, goes into the file he named.
    The editor's own copies (autosave, rescue) are not made of a text nobody can have changed. */
 if (s->f != NULL && s->f->ins == WPE_WRITE_WINDOW_READ_ONLY &&
     !(aim->kind == WRITE_AIM_COPY && aim->open == WRITE_OPEN_NAMED))
 {
  o->err = EACCES;
  o->read_only = 1;
  return;
 }
 if (write_target_is_kept_copy(aim))
 {
  o->err = WPE_WRITE_REPLACED_ERR;
  o->kept_copy_target = 1;
  return;
 }
 if (write_test_rescue_no_room(aim))
 {
  o->err = ENOSPC;
  return;
 }
 wpe_write_guard_enter();
 watched = write_end_watch_for(&watch, s, path, aim);
 write_end_watch = (watched ? &watch : NULL);
 if (write_run_open(s, path, backup, aim, &t, &bk, o) == 0)
  write_run_finish(s, path, &t, &bk, o);
 write_end_watch = outer;
 if (watched)
  write_end_watch_done(&watch, o);
 wpe_write_guard_leave();
}

/**
 * write_aim_make - Say what a write is for.
 * @aim: receives it; @kind: save, replace or copy; @own: the identity of the
 * file the window read, or NULL; @replaced: what to do when the name leads to
 * another file; @open: how the name is opened.
 *
 * A revert adds its recorded mode afterwards (write_aim_record).
 */
static void write_aim_make(WriteAim *aim, WriteAimKind kind, const WpeFileIdentity *own,
                           const WriteReplacedPolicy *replaced, WriteOpenHow open)
{
 memset(aim, 0, sizeof *aim);
 aim->kind = kind;
 aim->own = own;
 aim->replaced = *replaced;
 aim->open = open;
 aim->dirfd = AT_FDCWD;
}

/** write_aim_record - A revert's aim wears again the twelve bits it recorded. */
static void write_aim_record(WriteAim *aim, mode_t recorded)
{
 aim->has_recorded = 1;
 aim->recorded = recorded;
}

/** write_source_window - A window's rows from (xa, ya) to (xe, ye) as a source. */
static void write_source_window(WriteSource *s, FENSTER *f, int xa, int ya, int xe, int ye)
{
 memset(s, 0, sizeof *s);
 s->f = f;
 s->r.xa = xa;
 s->r.ya = ya;
 s->r.xe = xe;
 s->r.ye = ye;
}

/** write_source_text - A text of @len bytes, which has no window, as a source. */
static void write_source_text(WriteSource *s, const char *text, size_t len)
{
 memset(s, 0, sizeof *s);
 s->text = text;
 s->len = len;
}

/**
 * wpe_write_range - Write a range of a window's text to a file the user named.
 * @f: the window; @path: the file; @xa, @ya, @xe, @ye: the range; @backup: 1
 * to keep an existing file's old content in its .bak; @o: receives the outcome.
 * Return: 0 when written, -1 when not (the outcome says why).
 *
 * For Block Write and the print copy: the user finds the file holding the
 * block as the window wrote it, in the window's own line style, and a write
 * that fails says so instead of leaving a missing file.  The file is a copy:
 * it is never given a setuid, setgid or sticky bit, not even over a file that
 * had one, so a block of a setgid program never leaves a second program.
 */
int wpe_write_range(FENSTER *f, const char *path, int xa, int ya, int xe, int ye, int backup,
                    WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_window(&s, f, xa, ya, xe, ye);
 write_aim_make(&aim, WRITE_AIM_COPY, NULL, &write_replaced_as_copy, WRITE_OPEN_NAMED);
 write_run(&s, path, backup, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_copy - Write a window's whole text to a copy the editor named.
 * @f: the window; @path: the copy's name (the autosave's .ASV, the emergency
 * save's .ESV, the hook's post-edit copy); @o: receives the outcome, with
 * @path in o->path.
 * Return: 0 when the copy holds the text, -1 when not (the outcome says why).
 *
 * What the user gets: the copy the editor keeps beside a file is never
 * written through a link or into a file that somebody else put at its name.
 * An old copy of ours (a regular file of this user) is replaced by a new
 * file; anything else there is left alone and said (o->planted), with
 * nothing written.  The new file has the window's nine permission bits
 * before its first byte, never a special bit, and no .bak is made: the copy
 * is not the user's file.
 */
int wpe_write_copy(FENSTER *f, const char *path, WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 if (!wpe_write_window_is_a_file(f))
 {
  memset(o, 0, sizeof *o);
  o->status = WPE_WRITE_DECLINED;
  o->not_a_file = 1;
  return(-1);
 }
 write_source_window(&s, f, 0, 0, E_BUFFER_ROW_END(e_window_text(f)), e_window_text(f)->mxlines - 1);
 write_aim_make(&aim, WRITE_AIM_COPY, NULL, &write_replaced_as_copy, WRITE_OPEN_NEW);
 write_run(&s, path, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_copy_new - Write a window's whole text to a name nothing holds.
 * @f: the window; @path: the copy's name; @o: receives the outcome.
 * Return: 0 when written; -1 when not, and o->planted says the name is taken
 * (by a file, a link, even one that leads nowhere): nothing was touched and
 * the caller takes the next name.
 *
 * What the user gets: the rescue copy of one window never replaces any other
 * file, a copy of another window of this run or one an earlier session left.
 * The file is made with O_EXCL, so no earlier look at the name is needed and
 * the call is safe in the signal handler.
 */
int wpe_write_copy_new(FENSTER *f, const char *path, WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 if (!wpe_write_window_is_a_file(f))
 {
  memset(o, 0, sizeof *o);
  o->status = WPE_WRITE_DECLINED;
  o->not_a_file = 1;
  return(-1);
 }
 write_source_window(&s, f, 0, 0, E_BUFFER_ROW_END(e_window_text(f)), e_window_text(f)->mxlines - 1);
 write_aim_make(&aim, WRITE_AIM_COPY, NULL, &write_replaced_as_copy, WRITE_OPEN_NEW_ONLY);
 write_run(&s, path, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_copy_remove - Remove a copy the editor named when its window closes.
 * @path: the copy's name; @own: the identity of the copy this window wrote
 * or read in this session.
 *
 * What the user gets: closing a window leaves no .ASV or .ESV that it made
 * itself, while a copy from an earlier session (the one "wpe -r" brings
 * back) or one the user made is never deleted by a plain close.  Only the
 * very file the window wrote, still a regular file of this user, is removed:
 * a file that took the copy's name, even with its inode number, is not.
 */
void wpe_write_copy_remove(const char *path, const WpeFileIdentity *own)
{
 struct stat st;
 WpeSeen now;

 if (own == NULL || !own->known)
  return;
 if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid())
  return;
 if (wpe_seen_look_name(path, 0, &now) != 0 || !wpe_write_identity_is(own, &now))
  return;
 (void)unlink(path);
}

/** The result of one try to put a new copy in place of an old one. */
#define WRITE_SWAP_DONE     0
#define WRITE_SWAP_CHANGED  1     /* the old copy is not the file that was looked at */
#define WRITE_SWAP_FAILED  (-1)   /* nothing was touched: the new text could not be made whole */

/** How many temporary names a rescue copy's swap tries before it gives up. */
#define WRITE_TEMP_NAMES     3

/**
 * write_copy_lock_take - Ask for the folder's lock, and never wait for it.
 * @fd: the folder.
 * Return: 1 when the lock is held, 0 when another program holds it (or the system refuses it).
 *
 * What the user gets: a program that holds a lock on the folder (a build, a backup) can never keep
 * the editor from ending: the copy matters more than the order, so the end goes on without the lock,
 * and the check that the old copy is still the file that was looked at stands.  Two editors ended
 * together may then both look for the oldest copy; the one that finds it changed looks again.
 */
static int write_copy_lock_take(int fd)
{
 return(flock(fd, LOCK_EX | LOCK_NB) == 0);
}

/**
 * write_copy_lock - Take the folder's lock for rescue copies.
 * @target: a copy's name.
 * Return: a descriptor to close when done, or -1 (no lock: the calls then
 * rely on the identity check alone).
 *
 * Two editors ended together (a logout sends the same signal to all) would
 * both look for the oldest copy.  The folder itself is locked with flock, so
 * the second looks after the first has finished, and a crash releases it.
 */
static int write_copy_lock(const char *target)
{
 const char *leaf = strrchr(target, '/');
 char folder[WPE_PATH_SIZE];
 int fd;

 if (leaf == NULL)
 {
  if (WPE_FMT_WHOLE(folder, ".") != WPE_FMT_OK)
   return(-1);
 }
 else if (leaf == target)
 {
  if (WPE_FMT_WHOLE(folder, "/") != WPE_FMT_OK)
   return(-1);
 }
 else if (WPE_FMT_WHOLE(folder, "%.*s", (int)(leaf - target), target) != WPE_FMT_OK)
  return(-1);
 fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0)
  return(-1);
 if (!write_copy_lock_take(fd))
 {
  close(fd);
  return(-1);
 }
 return(fd);
}

/**
 * write_copy_swap - Write the window whole under a temporary name, then put
 * it in place of an old copy in one rename.
 * @f: the window; @target: the old copy; @expect: the file that was looked at
 * when the target was chosen; @o: receives the outcome.
 * Return: WRITE_SWAP_DONE, WRITE_SWAP_CHANGED or WRITE_SWAP_FAILED.
 *
 * The old copy is touched only after the new text is whole and on disk, and
 * only if it is still the very file that was looked at.  A write that fails
 * removes its own temporary file and leaves every copy as it was.
 */
static int write_copy_swap(FENSTER *f, const char *target, const WpeFileIdentity *expect,
                           WpeWriteOutcome *o)
{
 char temp[WPE_PATH_SIZE];
 const char *leaf = strrchr(target, '/');
 WpeSeen now;

 int attempt, made = -1;

 /* A temporary name a killed editor of the same process number left is a name that is taken:
    the next one is tried, so the text is not lost to a leftover. */
 for (attempt = 1; attempt <= WRITE_TEMP_NAMES && made != 0; attempt++)
 {
  if (WPE_FMT_WHOLE(temp, "%.*s.xwpe-copy-%ld-%d.tmp", leaf ? (int)(leaf - target) + 1 : 0,
                    target, (long)getpid(), attempt) != WPE_FMT_OK)
  {
   memset(o, 0, sizeof *o);
   o->status = WPE_WRITE_FAILED;
   o->err = ENAMETOOLONG;
   return(WRITE_SWAP_FAILED);
  }
  made = wpe_write_copy_new(f, temp, o);
  if (made != 0 && !o->planted)
   return(WRITE_SWAP_FAILED);
 }
 if (made != 0)
  return(WRITE_SWAP_FAILED);
 if (wpe_seen_look_name(target, 0, &now) != 0 || !wpe_write_identity_is(expect, &now) ||
     !wpe_seen_same_text_stamps(expect, &now))
 {                                   /* not the very file looked at: same inode, size and time */
  (void)unlink(temp);
  return(WRITE_SWAP_CHANGED);
 }
 if (rename(temp, target) != 0)
 {
  o->err = errno;
  o->status = WPE_WRITE_FAILED;
  (void)unlink(temp);
  return(WRITE_SWAP_FAILED);
 }
 write_set_path(o, target);
 return(WRITE_SWAP_DONE);
}

/**
 * wpe_write_copy_over - Write a window's rescue copy over the copy it was
 * recovered from.
 * @f: the window; @path: that copy; @expect: the identity the window took when
 * it read it; @o: receives the outcome.
 * Return: 0 when it was written, -1 when not (the copy was changed or removed
 * by someone else, or the text could not be written): nothing is touched then.
 *
 * What the user gets: a window brought back by wpe -r owns the copy it came
 * from, so five ends in a row leave one copy of it, not a new one each time,
 * and a copy another program changed meanwhile is never written over.
 */
int wpe_write_copy_over(FENSTER *f, const char *path, const WpeFileIdentity *expect, WpeWriteOutcome *o)
{
 int r;

 /* No lock: the window's own copy is nobody else's, and the one rename is checked against the
    file that was looked at. */
 if (!wpe_write_window_is_a_file(f))
 {
  memset(o, 0, sizeof *o);
  o->status = WPE_WRITE_DECLINED;
  o->not_a_file = 1;
  r = WRITE_SWAP_FAILED;
 }
 else
  r = write_copy_swap(f, path, expect, o);
 return(r == WRITE_SWAP_DONE ? 0 : -1);
}

/**
 * wpe_write_copy_give_way - Every name of a window's rescue copy is taken:
 * write the new text over the oldest of them.
 * @f: the window; @paths: the names, @count of them; @o: receives the outcome
 * (o->path is the copy replaced).
 * Return: 0 when it was written, -1 when no copy could be given up or the text
 * could not be written (every copy is then as it was).
 *
 * The new text is written whole and synced under a temporary name first; the
 * oldest copy (a regular file of this user) is replaced in one rename, and
 * only while it is still the file that was looked at.  Two editors ended
 * together take turns under the folder's lock, and after a change the oldest
 * is looked for again, so the copy a live end has just written is never the
 * one that goes.
 */
int wpe_write_copy_give_way(FENSTER *f, char *const *paths, int count, WpeWriteOutcome *o)
{
 int lock = count > 0 ? write_copy_lock(paths[0]) : -1;
 int attempt, k, oldest, r = WRITE_SWAP_FAILED;
 WpeSeen look, oldest_look;
 struct stat st;

 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 for (attempt = 0; attempt < count; attempt++)
 {
  oldest = -1;
  for (k = 0; k < count; k++)
  {
   if (lstat(paths[k], &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
       wpe_seen_look_name(paths[k], 0, &look) != 0)
    continue;
   if (oldest < 0 || st.st_mtime < wpe_seen_mtime(&oldest_look))
   {
    oldest = k;
    oldest_look = look;
   }
  }
  if (oldest < 0)
   break;
  {
   WpeFileIdentity id;

   wpe_write_identity_set(&id, &oldest_look);
   r = write_copy_swap(f, paths[oldest], &id, o);
  }
  if (r != WRITE_SWAP_CHANGED)
   break;
 }
 if (lock >= 0)
  close(lock);
 return(r == WRITE_SWAP_DONE ? 0 : -1);
}

/**
 * wpe_write_copies_forget - A new window has made and read no copy.
 * @c: the window's copies.
 */
void wpe_write_copies_forget(WpeWindowCopies *c)
{
 memset(c, 0, sizeof *c);
}

/**
 * write_open_how_of - How a name is opened, from the caller's flags.
 * @flags: WPE_WRITE_NOFOLLOW or 0.
 */
static WriteOpenHow write_open_how_of(int flags)
{
 if (flags & WPE_WRITE_NOFOLLOW)
  return(WRITE_OPEN_NAMED_NOFOLLOW);
 return(WRITE_OPEN_NAMED);
}

/**
 * write_text_kind - What a text written into a user's file is for.
 * @own: the identity of the window open on the file, or NULL.
 * Return: a save of that window's file, or, with no window, a replace of
 * the file at the name.
 */
static WriteAimKind write_text_kind(const WpeFileIdentity *own)
{
 if (own != NULL && own->known)
  return(WRITE_AIM_SAVE);
 return(WRITE_AIM_REPLACE);
}

/**
 * write_place_hold - Hold the folder of a judged place for a write, when the caller asks for it.
 * @path: the file; @flags: with WPE_WRITE_PLACE_JUDGED its folder is opened, else nothing is;
 * @dirfd: receives the folder, or AT_FDCWD; @o: receives the refusal.
 * Return: 0, or -1 when the folder cannot be reached without following a link (@o says why).
 */
static int write_place_hold(const char *path, int flags, int *dirfd, WpeWriteOutcome *o)
{
 const char *leaf;

 *dirfd = AT_FDCWD;
 if (!(flags & WPE_WRITE_PLACE_JUDGED))
  return(0);
 *dirfd = wpe_seen_place_folder(path, &leaf, &o->way_is_a_link);
 if (*dirfd >= 0)
  return(0);
 o->err = write_error_number(errno);
 return(-1);
}

/** write_place_release - Close what write_place_hold opened. */
static void write_place_release(int dirfd)
{
 if (dirfd != AT_FDCWD)
  close(dirfd);
}

/**
 * write_text_run - Write a whole text into a user's file under a policy for
 * a name that leads to another file than the window read.
 * @path, @text, @own, @flags, @expect, @o: as for wpe_write_save_text;
 * @policy: refuse, ask, or write what the user said Yes about.
 * Return: 0 when the file holds the text, -1 when not.
 */
static int write_text_run(const char *path, const char *text, const WpeFileIdentity *own, int flags,
                          const WriteReplacedPolicy *policy, const WpeWriteExpect *expect,
                          WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_text(&s, text, strlen(text));
 s.wrote = &o->wrote;
 write_aim_make(&aim, write_text_kind(own), own, policy, write_open_how_of(flags));
 aim.expect = expect;
 aim.copy_flags = (flags & WRITE_COPY_FLAGS);
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 write_set_path(o, path);
 if (write_place_hold(path, flags, &aim.dirfd, o) != 0)
  return(-1);
 write_run(&s, path, 1, &aim, o);
 write_place_release(aim.dirfd);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_save_text - Write a whole text into a file of the user's, as a
 * Save does.
 * @path: the file; @text: the bytes; @own: the identity of the window open on
 * that file, or NULL; @flags: WPE_WRITE_NOFOLLOW to refuse a link at the end
 * of @path; @expect: what the caller saw at the name, or NULL; @o: receives
 * the outcome.
 * Return: 0 when the file holds the text, -1 when not (the outcome says why).
 *
 * What the user gets when the assistant changes a file: the old text kept in
 * its .bak, a program's setuid, setgid or sticky bit still on it after the
 * text is on disk (or named, when the system would not keep it), and, when
 * a window is open on the file, a refusal instead of a write into a different
 * file that took the name since the window read it.  A file that is not the
 * one the caller looked at, or has gained a name since, is refused too, and
 * so is a pipe or a device: the assistant never writes where the user was not
 * shown.  This face refuses: it has no one to ask.  A caller that can show
 * the question asks first, as Save does, and writes only on a Yes.
 */
int wpe_write_save_text(const char *path, const char *text, const WpeFileIdentity *own, int flags,
                        const WpeWriteExpect *expect, WpeWriteOutcome *o)
{
 return(write_text_run(path, text, own, flags, &write_replaced_refuse, expect, o));
}

/**
 * wpe_write_save_text_ask - The same Save of a text, for a caller that can
 * ask the user when the window's file was replaced on disk.
 * @path, @text, @own, @flags, @expect, @o: as for wpe_write_save_text;
 * @asked: NULL on the first pass, else the file the user said Yes about.
 * Return: 0 when the file holds the text, -1 when not.
 *
 * What the user gets: when the name leads to another file than the one the
 * window read, a plain file of the user's own with no setuid, setgid or
 * sticky bit, the assistant does not refuse and does not write behind the
 * user's back; it asks, as Save does.  The first pass (@asked NULL) writes
 * nothing and sets o->ask_overwrite with the file in o->asked; the caller
 * shows the question and, on a Yes, calls again with that identity in
 * @asked.  That pass writes the text as a copy: the file gets no special
 * bit and the window takes it as its own.  Only the file the user was asked
 * about is written; one that took the name while the box was up is refused.
 * A program, another user's file or one that is not a regular file is
 * refused on the first pass, as it is for Save.
 */
int wpe_write_save_text_ask(const char *path, const char *text, const WpeFileIdentity *own,
                            int flags, const WpeFileIdentity *asked, const WpeWriteExpect *expect,
                            WpeWriteOutcome *o)
{
 WriteReplacedPolicy policy;

 if (asked == NULL)
  policy = write_replaced_ask;
 else
 {
  policy.how = WRITE_REPLACED_ACCEPTED;
  policy.asked = *asked;
 }
 return(write_text_run(path, text, own, flags, &policy, expect, o));
}

/**
 * write_keep_open - Open the file whose text is to be kept, for reading only.
 * @dirfd: the folder held open, or AT_FDCWD;
 * @path: the file; @flags: WPE_WRITE_NOFOLLOW or 0; @expect: what the caller
 * saw at the name, or NULL; @t: receives the descriptor, fstat and look;
 * @o: receives the refusal.
 * Return: 1 when there is a regular file to copy (@t holds it open), 0 when
 * there is nothing to copy (no file, or not a regular file), -1 when the
 * file is refused (the outcome says why; nothing stays open).
 *
 * Never creates anything and never waits on a pipe: the file is opened for
 * reading without waiting, and the caller's look at the name is held to the
 * file opened, as a write holds it.
 */
static int write_keep_open(int dirfd, const char *path, int flags, const WpeWriteExpect *expect,
                           WriteTarget *t, WpeWriteOutcome *o)
{
 int follow = ((flags & WPE_WRITE_NOFOLLOW) ? O_NOFOLLOW : 0);
 int err;

 memset(t, 0, sizeof *t);
 t->fd = write_open_in(dirfd, path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | follow, 0);
 if (t->fd < 0 && errno == ENOENT)
 {
  if (expect == NULL || !expect->judged || !expect->exists)
   return(0);
  o->vanished = 1;
  o->err = WPE_WRITE_REPLACED_ERR;
  return(-1);
 }
 if (t->fd < 0)
 {
  o->err = write_error_number(errno);
  return(-1);
 }
 err = (fstat(t->fd, &t->st) == 0 ? 0 : errno);
 if (err == 0 && wpe_seen_look_fd(t->fd, &t->seen) != 0)
  err = errno;
 if (err == 0 && S_ISREG(t->st.st_mode))
  err = write_target_expected(t, expect, o);
 if (err != 0)
 {
  o->err = write_error_number(err);
  close(t->fd);
  return(-1);
 }
 if (S_ISREG(t->st.st_mode))
  return(1);
 close(t->fd);
 return(0);
}

/**
 * wpe_write_keep_old_text - See we_write.h.
 */
int wpe_write_keep_old_text(const char *path, int flags, const WpeWriteExpect *expect,
                            WpeWriteOutcome *o)
{
 WriteTarget t;
 WriteBackup bk;
 WriteCopyPlan plan;
 int found;

 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 write_set_path(o, path);
 if (write_place_hold(path, flags, &plan.dirfd, o) != 0)
  return(-1);
 found = write_keep_open(plan.dirfd, path, flags, expect, &t, o);
 if (found <= 0)
 {
  write_place_release(plan.dirfd);
  if (found == 0)
   o->status = WPE_WRITE_WRITTEN;
  return(found);
 }
 plan.flags = (flags & (WPE_WRITE_BACKUP_WHOLE_NAME | WPE_WRITE_BACKUP_REQUIRED));
 plan.expected = NULL;
 bk.held = 0;
 bk.fd = -1;
 wpe_write_guard_enter();
 bk.result = write_backup(path, &t.st, &plan, &bk.fd, o);
 wpe_write_guard_leave();
 write_place_release(plan.dirfd);
 close(t.fd);
 if (write_backup_refuses_save(&bk, o))
  return(-1);
 if (bk.result == BACKUP_SKIPPED)
 {
  o->err = write_error_number(o->backup_err);
  return(-1);
 }
 write_backup_release(&bk);
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/**
 * wpe_write_restore_text - Put a before image's text back into a file, with
 * the permission bits recorded with it.
 * @path: the file, already resolved by the caller; @text, @len: the bytes
 * (which may hold NUL bytes); @recorded: the twelve bits to give back, or
 * WPE_WRITE_NO_RECORDED_MODE; @own: the identity of the window open on the
 * file, or NULL; @expect: what the caller saw at the name, or NULL; @o:
 * receives the outcome.
 * Return: 0 when the file holds the text, -1 when not (the outcome says why).
 *
 * The name is opened without following a link at its end
 * (WRITE_OPEN_NAMED_NOFOLLOW): the caller resolved it once, and a link put
 * there since is refused.  A file that is not there is made with
 * WRITE_NEW_FILE_MODE (0666 less the umask) and then given the recorded nine
 * bits.  What the user gets: after a revert the file is what it was before
 * the assistant's run, a program still a program, and a bit the system would
 * not give back is named.  A file that no mode was recorded for (only a
 * command changed it) keeps the bits it has: its text goes back and nothing
 * else about it changes.  No .bak is made: the before image the text comes
 * from is the copy, and a revert leaves no new file beside the user's.
 */
int wpe_write_restore_text(const char *path, const char *text, size_t len, mode_t recorded,
                           const WpeFileIdentity *own, const WpeWriteExpect *expect,
                           WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_text(&s, text, len);
 write_aim_make(&aim, write_text_kind(own), own, &write_replaced_refuse, WRITE_OPEN_NAMED_NOFOLLOW);
 if (recorded != WPE_WRITE_NO_RECORDED_MODE)
  write_aim_record(&aim, recorded);
 aim.expect = expect;
 write_run(&s, path, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_restore_text_at - Put a text into a file named in an open folder, as wpe_write_restore_text does.
 * @dirfd: the folder, open; @leaf: the file's name in it (no slash); the rest as wpe_write_restore_text.
 * Return: 0 when the file holds the text, -1 when not (the outcome says why).
 *
 * What the user gets: a hook's change is written into the folder the editor opened and judged, never into
 * whatever a folder swapped for a link meanwhile leads to: no part of the path is looked up by name again.
 * The outcome's path is @leaf.
 */
int wpe_write_restore_text_at(int dirfd, const char *leaf, const char *text, size_t len, mode_t recorded,
                              const WpeFileIdentity *own, const WpeWriteExpect *expect,
                              WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_text(&s, text, len);
 write_aim_make(&aim, write_text_kind(own), own, &write_replaced_refuse, WRITE_OPEN_NAMED_NOFOLLOW);
 if (recorded != WPE_WRITE_NO_RECORDED_MODE)
  write_aim_record(&aim, recorded);
 aim.expect = expect;
 aim.dirfd = dirfd;
 write_run(&s, leaf, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * write_nul_confirmed- Before the first Save of a file that lost NUL bytes
 * when it was read, ask whether to write it without them.
 * @f: the window; @b: its buffer.
 *
 * A row cannot hold a NUL byte, so the file on disk is longer than what the
 * window holds.  Saving over it without a word would shorten a binary file
 * silently; answering No (or Cancel) leaves the disk as it is.
 * Return: 1 when the Save may go on (nothing was lost, or the user said Yes).
 */
static int write_nul_confirmed(FENSTER *f, BUFFER *b)
{
 char sentence[E_NUL_SAY_MAX], question[E_NUL_ASK_MAX];

 if (b->nul_dropped <= 0)
  return(1);
 e_eol_nul_sentence(b->nul_dropped, sentence, sizeof sentence);
 snprintf(question, sizeof question, "%s.\nSaving writes the file without them.\nSave anyway?",
          sentence);
 return(e_message(1, question, f) == 'Y');
}

/**
 * write_final_break_after - What the buffer records of its file's final
 * line break once the text was saved.
 * @f: the window saved; @b: its buffer.
 *
 * A save that wrote the break leaves the file ending on one.  A save that
 * kept the file's ending leaves the record as it was: a file that had no
 * final break still has none, and turning the option off later makes the
 * next save add it.
 */
static void write_final_break_after(FENSTER *f, BUFFER *b)
{
 if (f->ed->edopt & ED_KEEP_FILE_ENDING)
  return;
 b->final_break = E_FINAL_BREAK_HAD;
}

/**
 * write_window_listed - Is this window one of the desktop's text windows?
 * @f: the window.
 * Return: 1 for a text window the desktop holds, 0 for a file manager, a
 * list or a window that is gone (nothing to write).
 */
static int write_window_listed(FENSTER *f)
{
 if (!DTMD_ISTEXT(f->dtmd))
  return(0);
 return(e_window_is_open(f->ed, f));
}

/**
 * wpe_write_identity_take_fd - Remember the file a window just read.
 * @id: the window's FENSTER.file_id; @fd: the descriptor that read it.
 *
 * Known when it is a regular file; anything else (a device, a pipe) leaves
 * the window with no file to write into by identity.  Taken from the open
 * descriptor, never from a second look at the name, so it is the file whose
 * text the window holds.  The owner records its stamps and, where the system
 * has one, its birth time, so a later Save tells the file from another that
 * was given its inode number.
 */
void wpe_write_identity_take_fd(WpeFileIdentity *id, int fd)
{
 if (wpe_seen_look_fd(fd, id) != 0 || wpe_seen_kind(id) != S_IFREG)
  wpe_seen_forget(id);
}

/**
 * wpe_write_identity_forget - The window has read no file.
 * @id: the window's FENSTER.file_id.
 *
 * A new window, the clipboard and a window of a file that did not exist have
 * nothing to compare a later Save with: the save writes as a copy and the
 * window then takes the file it made.
 */
void wpe_write_identity_forget(WpeFileIdentity *id)
{
 memset(id, 0, sizeof *id);
}

/**
 * wpe_write_identity_set - A window now has the file another write made or kept.
 * @id: the window's FENSTER.file_id; @from: the identity the write reported
 * (WpeWriteOutcome.written).
 *
 * After the assistant's revert puts text back into a file, the window that
 * shows it keeps its identity, even when the revert had to make the file
 * again.
 */
void wpe_write_identity_set(WpeFileIdentity *id, const WpeFileIdentity *from)
{
 *id = *from;
}

/**
 * wpe_write_identity_is - Is this look the file the window read?
 * @id: a window's FENSTER.file_id; @now: a look at a file made just now.
 * Return: 1 when the judge proves it is that very file.
 *
 * Decides what is removed or written as the window's own, whatever name or
 * link the window was opened by.  A file that only has the same inode number
 * is not it.
 */
int wpe_write_identity_is(const WpeFileIdentity *id, const WpeSeen *now)
{
 return(id->known && wpe_seen_judge(id, now) == WPE_SEEN_SAME);
}

/**
 * wpe_write_identity_may_be - Could this look be the file the window read?
 * @id: a window's FENSTER.file_id; @now: a look at a file made just now.
 * Return: 1 when the window knows its file and nothing proves @now is
 * another one (the judge says SAME or UNSURE).
 *
 * What finds the window that is open on a file the assistant is about to
 * write.  A file whose stamps moved and that has no birth time to tell it
 * apart still has its window found, so the window's own guard asks the user
 * and the window is not lost.
 */
int wpe_write_identity_may_be(const WpeFileIdentity *id, const WpeSeen *now)
{
 return(id->known && wpe_seen_judge(id, now) != WPE_SEEN_OTHER);
}

/**
 * wpe_write_identity_differs - Did the window read a file not proven to be this one?
 * @id: a window's FENSTER.file_id; @now: a look at the file now at its name.
 * Return: 1 when the window knows the file it read and the judge does not say
 * SAME, 0 when it does, or when the window knows no file.
 *
 * What lets the editor say, before a write, that the file under the window's
 * name was replaced or changed.
 */
int wpe_write_identity_differs(const WpeFileIdentity *id, const WpeSeen *now)
{
 return(id->known && wpe_seen_judge(id, now) != WPE_SEEN_SAME);
}

void wpe_write_identity_stale(WpeFileIdentity *id)
{
 wpe_seen_make_stale(id);           /* no look will match it: the next Save asks, as for any change made outside */
}

/**
 * wpe_write_replacement_may_be_asked - May a replaced file be written on a Yes?
 * @path: the file now at the window's name.
 * Return: 1 when it is a plain file of the user's own with no setuid, setgid
 * or sticky bit (the owner's own rule, write_replaced_is_ours), else 0.
 *
 * What lets a caller that asks before it writes (the assistant's box under
 * ask) skip a question the owner would refuse after the Yes: a program,
 * another user's file or anything that is not a regular file is refused at
 * once, with the sentence, as when there is no one to ask.
 */
int wpe_write_replacement_may_be_asked(const char *path)
{
 struct stat st;

 if (wpe_test_fault_count(WPE_TEST_FAULT_WRITE_REPLACEMENT_CHECK_NO) != 0)
  return(0);                       /* the file changed after this look: the open decides otherwise */
 if (lstat(path, &st) != 0)
  return(0);
 return(write_replaced_is_ours(&st));
}

/**
 * wpe_write_identity_of_name - Take the identity of the file at a folder and name.
 * @dir, @name: where it is; @id: receives it.
 * Return: 1 when it is a regular file and @id is known, else 0 (@id forgotten).
 *
 * The one take by name: for a window that read a copy of its file (the
 * recovery reads the .ESV), whose own file is the one under the original
 * name.  A swap in that moment is the recovery's own and not seen.
 */
int wpe_write_identity_of_name(const char *dir, const char *name, WpeFileIdentity *id)
{
 char *path;

 wpe_write_identity_forget(id);
 if (dir == NULL || name == NULL)
  return(0);
 path = e_mkfilename((char *)dir, (char *)name);
 if (path == NULL)
  return(0);
 if (wpe_seen_look_name(path, 1, id) != 0 || wpe_seen_kind(id) != S_IFREG)
  wpe_seen_forget(id);
 FREE(path);
 return(id->known);
}

/**
 * wpe_write_overwrite_bits - What a write onto an existing file would do to
 * its special bits.
 * @path: the file the user picked; @own: the file the window read (its
 * FENSTER.file_id), or NULL for a block (always a copy); @drops, @stays:
 * receive the setuid, setgid and sticky bits the copy will not keep, and
 * those it will keep (only the sticky bit, of a file the user does not own).
 *
 * Asked before Save As or Write Block replaces a file, so the user is told
 * that the copy will not be a program, or that it will stay one, before
 * answering, not after.  Both are 0 for a file that is not regular, has no
 * such bit, or is the window's own file (which keeps them).  It uses the
 * identity rule of the write itself (write_purpose_for_target), so the
 * question and the write cannot disagree about which file is the window's.
 * A link is followed, as the write follows it.  The split is a prediction.
 * The owner or root may change a mode, so every bit drops.  For a file the
 * user does not own the system itself clears the setuid and setgid bits on
 * a write (Linux and the BSDs), so those drop too, and only the sticky bit
 * stays, because the call that would take it off is refused.  Where an ACL
 * or a capability makes this wrong, the status row after the write tells
 * the truth.
 */
void wpe_write_overwrite_bits(const char *path, const WpeFileIdentity *own, mode_t *drops,
                              mode_t *stays)
{
 struct stat st;
 WpeSeen now;
 mode_t bits;
 int can_drop;

 *drops = 0;
 *stays = 0;
 if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
  return;
 if (wpe_seen_look_name(path, 1, &now) != 0)
  return;
 if (write_purpose_for_target(own, &now, 0, NULL) == WRITE_PURPOSE_SAVE)
  return;
 bits = st.st_mode & WRITE_SPECIAL_BITS;
 can_drop = (st.st_uid == geteuid() || geteuid() == 0);
 if (can_drop)
  *drops = bits;
 else
 {
  *drops = bits & (S_ISUID | S_ISGID);
  *stays = bits & S_ISVTX;
 }
}

/**
 * write_window_text_is_file - Does the file hold exactly the window's text?
 * @s: the source, the window's rows; @path: the file.
 * Return: 1 when the bytes a Save would write are the bytes now in the file,
 * else 0 (also when either could not be taken: the safe answer).
 *
 * What lets two windows that hold the same text both be saved: there is
 * nothing to lose.  The window's text is made the way a Save makes it.
 */
static int write_window_text_is_file(const WriteSource *s, const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("file to compare", WRITE_COMPARE_MAX);
 WpeReadOutcome ro;
 char *mem = NULL, *disk;
 size_t memlen = 0, disklen = 0;
 FILE *m = open_memstream(&mem, &memlen);
 int same = 0;

 if (m == NULL)
  return(0);
 if (write_source_fill(s, m) != 0)
 {
  fclose(m);
  free(mem);
  return(0);
 }
 fclose(m);
 disk = wpe_read_text(path, &ask, &disklen, &ro);
 if (disk != NULL)
  same = (disklen == memlen && memcmp(disk, mem, memlen) == 0);
 free(disk);
 free(mem);
 return(same);
}

/**
 * write_window_pass - One try to write the whole window to its file.
 * @f: the window; @path: the file; @replaced: what to do when the name leads
 * to another file than the window read; @o: receives the outcome.
 *
 * The range is taken from the window's text now, so a pass that follows a
 * question writes what the window holds after the question, not before.
 */
static void write_window_pass(FENSTER *f, const char *path, const WriteReplacedPolicy *replaced,
                              WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_window(&s, f, 0, 0, E_BUFFER_ROW_END(e_window_text(f)), e_window_text(f)->mxlines - 1);
 write_aim_make(&aim, WRITE_AIM_SAVE, &f->file_id, replaced, WRITE_OPEN_NAMED);
 aim.judge_unseen = 1;
 aim.own_gen = f->file_gen;
 aim.own_hash = f->file_hash;
 write_run(&s, path, 1, &aim, o);
}

/**
 * write_file_is_newer_than_copy - Was the file written after the rescue copy
 * this window was recovered from?
 * @f: the window; @path: its file.
 * Return: 1 when it was, so the question says so.
 */
static int write_file_is_newer_than_copy(const FENSTER *f, const char *path)
{
 WpeSeen now;

 if (f->copies.esv_time == 0 || wpe_seen_look_name(path, 1, &now) != 0)
  return(0);
 return(wpe_seen_mtime(&now) > f->copies.esv_time);
}

/**
 * write_overwrite_accepted - A plain Save found another file under the name:
 * ask the user.
 * @f: the window; @path: the file; @o: the first pass's outcome.
 * Return: 1 for Yes.  No and Esc write nothing.
 *
 * Asked while no write is open, so nothing is held and no signal is
 * ignored while the box is up.
 */
static int write_overwrite_accepted(FENSTER *f, const char *path, const WpeWriteOutcome *o)
{
 char question[WPE_PATH_SIZE + 128];
 int yes;

 if (write_file_is_newer_than_copy(f, path))
  (void)WPE_FMT_SHOWN(question, "%s is newer than the copy this window was recovered "
                      "from. Write anyway?", write_base_name(path));
 else if (o->unsure)
  (void)WPE_FMT_SHOWN(question, "%s was changed or replaced since this window read it. "
                      "Write anyway?", write_base_name(path));
 else
  (void)WPE_FMT_SHOWN(question, "%s was replaced on disk since this window read it. "
                      "Overwrite it?", write_base_name(path));
 WpeMouseRestoreShape();
 yes = (e_message_default_no(question, f) == 'Y');
 WpeMouseChangeShape(WpeWorkingShape);
 return(yes);
}

/* 1 while a write of many windows is under way (Save all and quit, Save
   All): a window whose file changed under it is not asked about, it is left
   unwritten and marked, and the caller says which file and why. */
static int write_many;

/**
 * wpe_write_many_set - Say that the saves that follow are one for many windows.
 * @on: 1 to begin, 0 to end.
 *
 * What the user gets: Save All and Save all and quit never ask file by file
 * about a file that another window or program changed since the window read
 * it; they write the others and say which file was left, and why.
 */
void wpe_write_many_set(int on)
{
 write_many = on;
}

/**
 * write_refuse_unasked - A save for many found the file changed: leave it.
 * @f: the window; @o: the outcome, which asked to ask.
 */
static void write_refuse_unasked(FENSTER *f, WpeWriteOutcome *o)
{
 o->ask_overwrite = 0;
 o->status = WPE_WRITE_DECLINED;
 f->write_refused = 1;
}

/** Who is told that a window's file was written (the editor sets it; the
    programs that only link this owner leave it NULL). */
static void (*write_saved_hook)(struct FNST *f);
static void (*write_user_saved_hook)(struct FNST *f, const WpeWriteOutcome *o);

/**
 * wpe_write_set_saved_hook - Name who is told when a window's file has been
 * written.
 * @fn: called with the window after every successful Save; NULL for none.
 *
 * The editor names its language client here, so a server that builds on a
 * save hears of it from the one place a window's file is written.
 */
void wpe_write_set_saved_hook(void (*fn)(struct FNST *f))
{
 write_saved_hook = fn;
}

/**
 * wpe_write_set_user_saved_hook - Name who is told, with the outcome, when the user's own Save
 * has written a window's file.
 *
 * What the user gets: the assistant's review knows the editor made that save and does not list it
 * as a change of the run.
 */
void wpe_write_set_user_saved_hook(void (*fn)(struct FNST *f, const WpeWriteOutcome *o))
{
 write_user_saved_hook = fn;
}

/** Who is told the path just before the user's Save writes it. */
static void (*write_user_saving_hook)(const char *path);

/**
 * wpe_write_set_user_saving_hook - Name who is told before the user's own Save writes a file.
 *
 * What the user gets: the assistant's review sees what the save writes over, and lists a file the
 * run had changed as saved by him.
 */
void wpe_write_set_user_saving_hook(void (*fn)(const char *path))
{
 write_user_saving_hook = fn;
}

void wpe_write_set_far_hook(int (*answers)(const char *folder, int ms),
                            int (*spent)(const char *folder))
{
 write_folder_answers = answers;
 write_folder_spent = spent;
}

/**
 * write_name_may_lead_away - Is the file at @path somewhere else than the
 * folder that holds its name, so that it has to be asked too?
 *
 * A link leads away, and so does a file that is itself a mount point (a
 * container's bound file).  The mount point is told without a look at the
 * file, which would sleep on a dead mount.
 */
static int write_name_may_lead_away(const char *path)
{
 struct stat st;

 if (wpe_seen_is_mount_point(AT_FDCWD, path))
  return(1);
 return(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
}

/** write_clock_ms - The monotonic clock in milliseconds. */
static long write_clock_ms(void)
{
 struct timespec t;

 if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
  return(0);
 return((long)t.tv_sec * 1000L + (long)(t.tv_nsec / 1000000L));
}

/* The folders that gave the autosave no answer, each left alone for a while. */
#define WRITE_UNHEARD_MAX        16
#define WRITE_UNHEARD_FIRST_MS   5000L
#define WRITE_UNHEARD_LONGEST_MS 300000L

typedef struct
{
 char path[WPE_PATH_SIZE];     /* "": the place is free */
 long pause;                   /* how long it is left alone this time, ms */
 long until;                   /* the monotonic time from which it is asked again */
} WriteUnheard;

static WriteUnheard write_unheard[WRITE_UNHEARD_MAX];

/** write_unheard_find - The record of @path, or NULL. */
static WriteUnheard *write_unheard_find(const char *path)
{
 int i;

 for (i = 0; i < WRITE_UNHEARD_MAX; i++)
  if (write_unheard[i].path[0] != '\0' && strcmp(write_unheard[i].path, path) == 0)
   return(&write_unheard[i]);
 return(NULL);
}

/** write_unheard_place - A free record, or the one that would be asked again soonest. */
static WriteUnheard *write_unheard_place(void)
{
 WriteUnheard *place = &write_unheard[0];
 int i;

 for (i = 0; i < WRITE_UNHEARD_MAX; i++)
 {
  if (write_unheard[i].path[0] == '\0')
   return(&write_unheard[i]);
  if (write_unheard[i].until < place->until)
   place = &write_unheard[i];
 }
 return(place);
}

int wpe_write_unheard_paused(const char *path, long now_ms)
{
 const WriteUnheard *u = write_unheard_find(path);

 return(u != NULL && now_ms < u->until);
}

int wpe_write_unheard_note(const char *path, long now_ms)
{
 WriteUnheard *u = write_unheard_find(path);
 int first = (u == NULL);

 if (!first)
  u->pause = (u->pause < WRITE_UNHEARD_LONGEST_MS / 2 ? u->pause * 2 : WRITE_UNHEARD_LONGEST_MS);
 else
 {
  u = write_unheard_place();
  if (wpe_path_copy(u->path, sizeof u->path, path) != 0)
  {
   u->path[0] = '\0';
   return(1);
  }
  u->pause = WRITE_UNHEARD_FIRST_MS;
 }
 u->until = now_ms + u->pause;
 return(first);
}

void wpe_write_unheard_forget(const char *path)
{
 WriteUnheard *u = write_unheard_find(path);

 if (u != NULL)
  u->path[0] = '\0';
}

/** write_asked_ms - Ask @path; @took becomes the longest answer so far.  An answer ends the path's
 * pause.  Return: what @answers says. */
static int write_asked_ms(const char *path, int (*answers)(const char *folder, int ms), long *took)
{
 long asked = write_clock_ms(), ms;
 int yes = (*answers)(path, WPE_FAR_ANSWER_MS);

 ms = write_clock_ms() - asked;
 if (ms > *took)
  *took = ms;
 if (yes)
  wpe_write_unheard_forget(path);
 return(yes);
}

/**
 * write_window_unanswered - wpe_write_window_silent, the question alone.
 * @took: receives how long the slowest answer took, in milliseconds.
 */
static int write_window_unanswered(const FENSTER *f, int (*answers)(const char *folder, int ms),
                                   char *silent, size_t n, long *took)
{
 char path[WPE_PATH_SIZE];

 *took = 0;
 if (!write_asked_ms(f->dirct, answers, took))
 {
  if (wpe_path_copy(silent, n, f->dirct) != 0)
   silent[0] = '\0';
  return(1);
 }
 /* The folder answers, so the name in it can be looked at; where it leads may still be silent. */
 if (wpe_path_join(path, sizeof path, f->dirct, f->datnam) != 0 || !write_name_may_lead_away(path) ||
     write_asked_ms(path, answers, took))
  return(0);
 if (wpe_path_copy(silent, n, path) != 0)
  silent[0] = '\0';
 return(1);
}

int wpe_write_window_silent(const FENSTER *f, int (*answers)(const char *folder, int ms),
                            char *silent, size_t n)
{
 long took;

 if (answers == NULL || f->dirct == NULL || f->dirct[0] == '\0')
  return(0);
 if (write_window_unanswered(f, answers, silent, n, &took))
  return(1);
 if (write_ahead_of_far(f, took) && write_end_asked != NULL && (*write_end_asked)() && write_end_keep != NULL)
  (*write_end_keep)();             /* the end came during the question: before the write, not inside it */
 return(0);
}

/** write_window_paused - Is the window's folder, or what its name leads to, being left alone?
 * No call on the file system is made. */
static int write_window_paused(const FENSTER *f, long now_ms)
{
 char path[WPE_PATH_SIZE];

 if (wpe_write_unheard_paused(f->dirct, now_ms))
  return(1);
 return(wpe_path_join(path, sizeof path, f->dirct, f->datnam) == 0 &&
        wpe_write_unheard_paused(path, now_ms));
}

WpeAutosaveFolder wpe_write_autosave_folder(const FENSTER *f,
                                            int (*answers)(const char *folder, int ms))
{
 char silent[WPE_PATH_SIZE];

 if (f->dirct != NULL && write_window_paused(f, write_clock_ms()))
  return(WPE_AUTOSAVE_SILENT_SAID);
 if (!wpe_write_window_silent(f, answers, silent, sizeof silent))
  return(WPE_AUTOSAVE_HEARD);
 return(wpe_write_unheard_note(silent, write_clock_ms()) ? WPE_AUTOSAVE_SILENT
                                                         : WPE_AUTOSAVE_SILENT_SAID);
}

/**
 * write_window_unheard - The question before each pass of a Save over the file:
 * does the folder answer?  A slow one gets the copies of all unsaved text first.
 * @f: the window; @o: receives the outcome of a Save that is not tried.
 * Return: 1 when nobody answers, so nothing is to be written.
 */
static int write_window_unheard(const FENSTER *f, WpeWriteOutcome *o)
{
 char silent[WPE_PATH_SIZE];

 if (!wpe_write_window_silent(f, write_folder_answers, silent, sizeof silent))
  return(0);
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 o->err = ETIMEDOUT;
 o->no_answer = 1;
 o->asked_no_more = (write_folder_spent != NULL && (*write_folder_spent)(silent));
 write_set_path(o, f->datnam);
 return(1);
}

/**
 * write_window_after_question - The first pass found another file under the
 * name: ask, and write it as a copy on Yes.
 * @f: the window; @path: the file; @o: the first pass's outcome, replaced by
 * the outcome of the question.
 *
 * What the user gets: the box can stand for an hour, so the folder is asked
 * anew, and the text of every window is kept again before the write; the copies
 * made for the first pass went when the box read its key.
 */
static void write_window_after_question(FENSTER *f, const char *path, WpeWriteOutcome *o)
{
 WriteReplacedPolicy accepted;

 accepted.how = WRITE_REPLACED_ACCEPTED;
 accepted.asked = o->asked;
 if (!write_overwrite_accepted(f, path, o))
 {
  o->ask_overwrite = 0;
  o->status = WPE_WRITE_DECLINED;
  return;
 }
 if (!write_window_unheard(f, o))
  write_window_pass(f, path, &accepted, o);
}

/**
 * write_window_file - Write the whole window to the file its name says.
 * @f: the window; @plain_save: a Save onto the window's own name, which asks
 * or refuses when that name leads to another file (a Save As is a copy and
 * never asks); @o: receives the outcome.
 * Return: 0 when the file holds the text (or there is nothing to write),
 * -1 when it does not (declined or failed; the outcome says which).
 *
 * Asks first when the file had NUL bytes the window cannot hold.  On success
 * the window no longer reads as modified and takes the file it wrote as its
 * own; on any other outcome it stays as it is, so the user still has the text
 * and the next Save tries again.  The file the write opens is recognised as
 * the window's by the identity the window recorded when it read it
 * (write_purpose_for_target), never by looking at the name again.
 */
static int write_window_file(FENSTER *f, int plain_save, WpeWriteOutcome *o)
{
 char *path;

 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_WRITTEN;          /* nothing to write is written */
 f->write_refused = 0;
 if (!write_window_listed(f))
  return(0);
 if (plain_save && !wpe_write_window_is_a_file(f))
 {
  o->status = WPE_WRITE_DECLINED;
  o->not_a_file = 1;
  return(-1);
 }
 if (!write_nul_confirmed(f, e_window_text(f)))
 {
  o->status = WPE_WRITE_DECLINED;
  return(-1);
 }
 if (write_window_unheard(f, o))
  return(-1);
 path = e_mkfilename(f->dirct, f->datnam);
 if (path == NULL)
 {
  o->status = WPE_WRITE_FAILED;
  o->err = ENOMEM;
  return(-1);
 }
 WpeMouseChangeShape(WpeWorkingShape);
 if (write_user_saving_hook)
  write_user_saving_hook(path);
 write_window_pass(f, path, plain_save ? &write_replaced_ask : &write_replaced_as_copy, o);
 if (o->ask_overwrite && write_many)
  write_refuse_unasked(f, o);
 else if (o->ask_overwrite)
  write_window_after_question(f, path, o);
 FREE(path);
 if (o->status == WPE_WRITE_WRITTEN)
 {
  o->made_again = plain_save && o->created && f->file_id.known;   /* it had read a file, and the name was free */
  wpe_write_window_state_forget(f);      /* a Save As gave the window a file */
  wpe_write_window_wrote_file(f, &o->written, o->byte_sum);
  f->save = 0;
  write_final_break_after(f, e_window_text(f));
  e_window_text(f)->nul_dropped = 0;                /* the user knew, and the file is written */
  if (write_saved_hook)
   write_saved_hook(f);              /* a language server rebuilds on a save */
  if (write_user_saved_hook)
   write_user_saved_hook(f, o);      /* the assistant's review knows a save of the user's own */
 }
 WpeMouseRestoreShape();
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_file - Write the whole window to its own file: what Save does.
 * @f: the window; @o: receives the outcome.
 * Return: 0 when the file holds the text (or there is nothing to write),
 * -1 when it does not (declined or failed; the outcome says which).
 *
 * The file is the one the window holds, overwritten in place: the setuid,
 * setgid and sticky bits it has on disk when the save opens it are put back
 * after the text, so a setgid program saved from the editor is still one.
 */
int wpe_write_file(FENSTER *f, WpeWriteOutcome *o)
{
 return(write_window_file(f, 1, o));
}

/* --- text that is not a window's rows ------------------------------------- */

/**
 * write_fd_into - Write @len bytes to a descriptor and close it, judged.
 * @fd: an open descriptor, closed here; @text, @len: the bytes; @o: receives
 * the outcome (path and the rest are the caller's).
 */
static void write_fd_into(int fd, const char *text, size_t len, WpeWriteOutcome *o)
{
 size_t done = 0;
 ssize_t put;
 int err = 0;

 wpe_write_guard_enter();
 while (done < len)
 {
  put = write(fd, text + done, len - done);
  if (put < 0 && errno == EINTR)
   continue;
  if (put <= 0)
  {
   err = write_error_number(put < 0 ? errno : 0);
   break;
  }
  done += (size_t)put;
 }
 if (close(fd) != 0 && err == 0)
  err = errno;
 wpe_write_guard_leave();
 o->err = err;
 o->status = (err == 0 ? WPE_WRITE_WRITTEN : WPE_WRITE_FAILED);
}

/**
 * wpe_write_bytes_fd - Write @len bytes (NUL included) to an open descriptor and close it, judged.
 * @fd: the descriptor, closed here; @bytes, @len: the bytes; @o: receives the outcome.
 * Return: 0 when every byte and the close succeeded, else -1.
 *
 * For a file whose bytes are not text, such as the copy of a file the review listed: a full disk
 * is a failed outcome the caller reports, never a short file.
 */
int wpe_write_bytes_fd(int fd, const void *bytes, size_t len, WpeWriteOutcome *o)
{
 memset(o, 0, sizeof *o);
 write_fd_into(fd, (const char *)bytes, len, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/* --- The editor's own folders and files -------------------------------------- */

/** The mode of a folder the editor makes, and the bits that make one not
    private to its user. */
#define WRITE_OWN_DIR_MODE   0700
#define WRITE_OWN_OTHERS     (S_IRWXG | S_IRWXO)

/** How many folders a name below a base may have. */
#define WRITE_OWN_SUB_MAX    2

/**
 * write_own_base - The base folder of a kind, resolved by name.
 * @kind: which of the editor's folders; @buf/@n: receive its path.
 * Return: 0, or -1 when there is none (no home folder, no run folder).
 */
static int write_own_base(WpeOwnKind kind, char *buf, size_t n)
{
 switch (kind)
 {
 case WPE_OWN_STATE:
  return(wpe_state_dir(buf, n));
 case WPE_OWN_RUN:
  return(wpe_run_dir(buf, n));
 case WPE_OWN_CONFIG:
  return(wpe_config_dir(buf, n));
 case WPE_OWN_LEGACY:
  return(wpe_legacy_dir(buf, n));
 }
 return(-1);
}

int wpe_write_state_path(char *out, size_t n)
{
 return(write_own_base(WPE_OWN_STATE, out, n));
}

/**
 * write_own_name_ok - May this be one component of a folder or file name?
 * @name: the text; @len: how much of it is the component.
 * Return: 1 when it is a name the editor may make: not empty, not "." or "..".
 */
static int write_own_name_ok(const char *name, size_t len)
{
 if (len == 0 || len >= WPE_NAME_SIZE)
  return(0);
 if (len == 1 && name[0] == '.')
  return(0);
 return(!(len == 2 && name[0] == '.' && name[1] == '.'));
}

/**
 * write_own_sub_ok - May this be the folder below a base?
 * @sub: NULL, or one or two names joined by '/'.
 * Return: 1 when every component is a name and there are at most two.
 */
static int write_own_sub_ok(const char *sub)
{
 size_t parts = 0, len;

 if (sub == NULL)
  return(1);
 for (;;)
 {
  len = strcspn(sub, "/");
  if (!write_own_name_ok(sub, len))
   return(0);
  parts++;
  if (sub[len] == '\0')
   break;
  sub += len + 1;
 }
 return(parts <= WRITE_OWN_SUB_MAX);
}

/**
 * write_own_leaf_ok - May this be the name of a file in an own folder?
 * @leaf: the text.
 * Return: 1 when it is one component and not "." or "..".
 */
static int write_own_leaf_ok(const char *leaf)
{
 size_t len;

 if (leaf == NULL)
  return(0);
 len = strlen(leaf);
 return(strchr(leaf, '/') == NULL && write_own_name_ok(leaf, len));
}

/**
 * write_own_failed - Record why an own folder or file was refused.
 * @o: the outcome; @err: the errno; @planted: 1 when something that is not
 * the user's own folder holds the name.
 * Return: -1.
 */
static int write_own_failed(WpeWriteOutcome *o, int err, int planted)
{
 o->status = WPE_WRITE_FAILED;
 o->err = err;
 o->planted = planted;
 return(-1);
}

/**
 * write_own_make_above - Make the folders above a base that are missing.
 * @base: the base folder's path.
 *
 * Each is made 0700 and never judged: a link at ~/.local/state is the
 * user's own choice.  A failure is met when the base is opened.
 */
static void write_own_make_above(const char *base)
{
 char path[WPE_PATH_SIZE];
 size_t i, len = strlen(base);

 if (len == 0 || len >= sizeof path)
  return;
 memcpy(path, base, len + 1);
 for (i = 1; i < len; i++)
 {
  if (path[i] != '/')
   continue;
  path[i] = '\0';
  (void)mkdir(path, WRITE_OWN_DIR_MODE);
  path[i] = '/';
 }
}

/**
 * write_own_judge - Judge an open folder: the user's own, and the user's alone.
 * @fd: the folder, open.
 * Return: 0 when it may be used, else the errno that says why not (ENOTDIR
 * for something that is not a folder, EEXIST for another user's folder).
 *
 * A folder that others can read or write is made 0700, through the mode
 * owner: the conversations and before images in it are the user's alone.
 */
static int write_own_judge(int fd)
{
 struct stat st;
 WpeModeKept kept;

 if (fstat(fd, &st) != 0)
  return(errno);
 if (!S_ISDIR(st.st_mode))
  return(ENOTDIR);
 if (st.st_uid != geteuid())
  return(EEXIST);
 if ((st.st_mode & WRITE_OWN_OTHERS) == 0)
  return(0);
 return(wpe_write_set_mode_fd(fd, WRITE_OWN_DIR_MODE, &kept));
}

/**
 * write_own_planted - Is this errno the word for "not the user's own folder"?
 * @err: what write_own_judge or an open said.
 */
static int write_own_planted(int err)
{
 return(err == ENOTDIR || err == EEXIST);
}

/**
 * write_own_open_base - Open and judge the base folder of an own kind.
 * @base: its path; @how: make it or only look; @o: receives the refusal.
 * Return: the open folder, or -1.
 *
 * The base is resolved by name and a link at it is followed (a state folder
 * kept in a dotfiles tree is the user's choice); what is judged is the folder
 * it leads to.
 */
static int write_own_open_base(const char *base, WpeOwnHow how, WpeWriteOutcome *o)
{
 int fd, err;

 if (how == WPE_OWN_MAKE)
 {
  write_own_make_above(base);
  (void)mkdir(base, WRITE_OWN_DIR_MODE);
 }
 fd = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0)
 {
  err = errno;
  return(write_own_failed(o, err, write_own_planted(err)));
 }
 err = write_own_judge(fd);
 if (err != 0)
 {
  close(fd);
  return(write_own_failed(o, err, write_own_planted(err)));
 }
 return(fd);
}

/**
 * write_own_step - Go one folder down below the base, judged.
 * @fd: the folder we are in; @name: the next component (NUL-terminated);
 * @how: make it or only look; @o: receives the refusal.
 * Return: the open folder below, or -1.
 *
 * Nothing here follows a link: what is found at the name is looked at first,
 * and a link, another user's folder or a file is refused.
 */
static int write_own_step(int fd, const char *name, WpeOwnHow how, WpeWriteOutcome *o)
{
 struct stat st;
 int below, err;

 if (how == WPE_OWN_MAKE)
  (void)mkdirat(fd, name, WRITE_OWN_DIR_MODE);
 if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0)
  return(write_own_failed(o, errno, 0));
 if (S_ISLNK(st.st_mode))
  return(write_own_failed(o, EEXIST, 1));
 if (!S_ISDIR(st.st_mode))
  return(write_own_failed(o, ENOTDIR, 1));
 below = openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
 if (below < 0)
  return(write_own_failed(o, errno, 0));
 err = write_own_judge(below);
 if (err != 0)
 {
  close(below);
  return(write_own_failed(o, err, write_own_planted(err)));
 }
 return(below);
}

/**
 * write_own_walk - Walk the components of @sub below an open base, judging each.
 * @fd: the base, open (closed here); @sub: NULL or one or two names;
 * @how: make or look; @o: receives the refusal.
 * Return: 0 when every component is the user's own folder, else -1.
 */
static int write_own_walk(int fd, const char *sub, WpeOwnHow how, WpeWriteOutcome *o)
{
 char name[WPE_NAME_SIZE];
 size_t len;
 int below;

 while (sub != NULL && *sub != '\0')
 {
  len = strcspn(sub, "/");
  memcpy(name, sub, len);
  name[len] = '\0';
  below = write_own_step(fd, name, how, o);
  close(fd);
  if (below < 0)
   return(-1);
  fd = below;
  sub += len + (sub[len] == '/' ? 1 : 0);
 }
 close(fd);
 return(0);
}

/**
 * write_own_path - The path of an own folder: the base, then @sub.
 * @path/@n: receive it; @base: the base's path; @sub: NULL or below it.
 * Return: 0, or -1 when it does not fit.
 */
static int write_own_path(char *path, size_t n, const char *base, const char *sub)
{
 if (sub == NULL)
  return(wpe_path_copy(path, n, base));
 return(wpe_path_join(path, n, base, sub));
}

/**
 * wpe_own_dir - Resolve and judge one of the editor's own folders.
 * @kind: the state, run or configuration folder; @sub: NULL, or the folder
 * below it (one or two names joined by '/'); @how: WPE_OWN_MAKE or
 * WPE_OWN_LOOK; @d: receives the folder's path; @o: receives the refusal.
 * Return: 0 when the folder is the user's own and private, else -1.
 *
 * What the user gets: what the editor keeps for itself (the conversation, the
 * before images of a run, the lists it hands to git) is in a folder that is
 * the user's alone, made when it is first needed, and never in a folder a
 * cloned repository could have planted, and with no home folder known it is
 * said so instead of written under the folder the editor was started in.  A
 * reader that only looks never leaves a folder behind.
 */
int wpe_own_dir(WpeOwnKind kind, const char *sub, WpeOwnHow how, WpeOwnDir *d, WpeWriteOutcome *o)
{
 char base[WPE_PATH_SIZE];
 int fd;

 memset(o, 0, sizeof *o);
 d->path[0] = '\0';
 o->status = WPE_WRITE_FAILED;
 if (!write_own_sub_ok(sub))
  return(write_own_failed(o, EINVAL, 0));
 if (write_own_base(kind, base, sizeof base) != 0)
 {
  o->no_place = 1;
  return(write_own_failed(o, ENOENT, 0));
 }
 if (write_own_path(d->path, sizeof d->path, base, sub) != 0)
  return(write_own_failed(o, ENAMETOOLONG, 0));
 write_set_path(o, d->path);
 fd = write_own_open_base(base, how, o);
 if (fd < 0 || write_own_walk(fd, sub, how, o) != 0)
  return(-1);
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/**
 * wpe_write_own_bytes - Write a file of the editor's own folder, new and private.
 * @kind, @sub: the folder (see wpe_own_dir); @leaf: the file's name, one
 * component; @bytes, @len: the content, which may hold NUL bytes; @o: receives
 * the outcome, with the path.
 * Return: 0 when the file holds the bytes, else -1.
 *
 * What the user gets: the conversation, a before image or a recorded mode is
 * never written through a link or into a file that somebody else put at its
 * name, and is readable by the user alone from its first byte.  An old file
 * of ours is replaced by a new one; anything else at the name is left alone
 * and said.
 *
 * How: the folders are judged on open descriptors (wpe_own_dir).  The final
 * leaf is then reached by name, inside a folder just proven to be the user's
 * alone at 0700, so nobody else can put anything there between the judgement
 * and the write; the file itself is made with O_EXCL and O_NOFOLLOW.
 */
int wpe_write_own_bytes(WpeOwnKind kind, const char *sub, const char *leaf, const char *bytes,
                        size_t len, WpeWriteOutcome *o)
{
 char path[WPE_PATH_SIZE];
 WpeOwnDir d;
 WriteSource s;
 WriteAim aim;

 if (!write_own_leaf_ok(leaf))
 {
  memset(o, 0, sizeof *o);
  (void)write_own_failed(o, EINVAL, 0);
  return(-1);
 }
 if (wpe_own_dir(kind, sub, WPE_OWN_MAKE, &d, o) != 0)
  return(-1);
 if (wpe_path_join(path, sizeof path, d.path, leaf) != 0)
  return(write_own_failed(o, ENAMETOOLONG, 0));
 write_source_text(&s, bytes, len);
 write_aim_make(&aim, WRITE_AIM_COPY, NULL, &write_replaced_as_copy, WRITE_OPEN_NEW);
 write_run(&s, path, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/**
 * wpe_write_own_remove - Remove a file the editor keeps in its own folder.
 * @kind, @sub, @leaf: as for wpe_write_own_bytes.
 *
 * Only a regular file of this user is removed, so closing a conversation or
 * finishing a run never deletes something that is not ours.  A folder that
 * is not there is nothing to remove, and none is made.
 *
 * How: the folders are judged on open descriptors (wpe_own_dir).  The leaf
 * is then looked at and removed by name, inside a folder just proven to be the
 * user's alone at 0700.
 */
void wpe_write_own_remove(WpeOwnKind kind, const char *sub, const char *leaf)
{
 char path[WPE_PATH_SIZE];
 WpeWriteOutcome o;
 struct stat st;
 WpeOwnDir d;

 if (!write_own_leaf_ok(leaf))
  return;
 if (wpe_own_dir(kind, sub, WPE_OWN_LOOK, &d, &o) != 0)
  return;
 if (wpe_path_join(path, sizeof path, d.path, leaf) != 0)
  return;
 if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid())
  (void)unlink(path);
}

/**
 * wpe_write_own_remove_dir - Remove an empty folder the editor kept below one of its own folders.
 * @kind, @sub: as for wpe_write_own_bytes; @sub names the folder to remove.
 *
 * What the user gets: a run that kept long results and then cleared them
 * leaves no empty folder behind in the state folder.  Only an empty folder
 * of this user is removed (rmdir refuses one that holds anything), and a
 * folder that is not there is nothing to remove, and none is made.
 */
void wpe_write_own_remove_dir(WpeOwnKind kind, const char *sub)
{
 WpeWriteOutcome o;
 struct stat st;
 WpeOwnDir d;

 if (!sub)
  return;
 if (wpe_own_dir(kind, sub, WPE_OWN_LOOK, &d, &o) != 0)
  return;
 if (lstat(d.path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid())
  (void)rmdir(d.path);
}

/** The suffix of the name a record is written under before it is renamed into place. */
#define WRITE_RECORD_TEMP_SUFFIX ".tmp"

/**
 * write_record_put - Write the bytes of a record into its new file, through the owner's one byte loop, flush them to the disk and close it.
 * @fd: the file, closed here; @bytes, @len: the content.
 * Return: 0, or the errno of what failed.
 */
static int write_record_put(int fd, const char *bytes, size_t len, int flush)
{
 WpeWriteOutcome o;
 int again = dup(fd), err = 0;     /* the byte loop closes @fd; the flush needs the file open after it */

 memset(&o, 0, sizeof o);
 write_fd_into(fd, bytes, len, &o);
 err = o.err;
 if (again < 0)
  return(err != 0 ? err : errno);
 if (flush && err == 0 && wpe_platform_fsync(again) != 0)
  err = errno;
 close(again);
 return(err);
}

/**
 * write_record_temp_make - Make the temporary file a record is written into.
 * @temp: its name; @fd: receives it, open and private.
 * Return: 0, or the errno; EEXIST when something that is not ours is there.
 */
static int write_record_temp_make(const char *temp, int *fd)
{
 int err = write_chosen_clear_old(temp);

 if (err != 0)
  return(err);
 return(wpe_write_create_private(AT_FDCWD, temp, WPE_WRITE_COPY_MODE, fd));
}

/**
 * write_record_sync_folder - Make a rename into a folder reach the disk.
 * @path: the file that was renamed into place; its folder is synced.
 * A folder that cannot be synced is not a failure: the record is whole.
 */
static void write_record_sync_folder(const char *path)
{
 char dir[WPE_PATH_SIZE], *slash;
 int fd;

 if (wpe_path_copy(dir, sizeof dir, path) != 0 || (slash = strrchr(dir, '/')) == NULL || slash == dir)
  return;
 *slash = '\0';
 fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0)
  return;
 (void)wpe_platform_fsync(fd);
 close(fd);
}

static int write_record_whole(const char *path, const char *bytes, size_t len, WpeWriteOutcome *o, int flush);

/**
 * wpe_write_record - Put a record of the editor's own whole at a name, or not at all.
 * @path: a name inside a folder of the editor's own (wpe_own_dir, or one made
 * by wpe_write_record_folder); @bytes, @len: the content, which may hold NUL
 * bytes; @o: receives the outcome, with the path.
 * Return: 0 when the record is on the disk under its name, else -1.
 *
 * What the user gets: a record that must survive the editor being killed (the
 * look the next editor takes at what a command left) is never found half
 * written under its name.  It is made private from its first byte under a
 * name of its own beside it, flushed, and renamed into place, then the
 * folder is flushed.  A leftover of an earlier run under the temporary name
 * is replaced, anything else there is left alone and said (planted).
 */
int wpe_write_record(const char *path, const char *bytes, size_t len, WpeWriteOutcome *o)
{
 return(write_record_whole(path, bytes, len, o, 1));
}

/** wpe_write_record_unflushed - See we_write.h. */
int wpe_write_record_unflushed(const char *path, const char *bytes, size_t len, WpeWriteOutcome *o)
{
 return(write_record_whole(path, bytes, len, o, 0));
}

/**
 * write_record_whole - The body of both record writers.
 * @flush: 1 to flush the file and its folder to the disk, 0 to leave that to the system.
 */
static int write_record_whole(const char *path, const char *bytes, size_t len, WpeWriteOutcome *o, int flush)
{
 char temp[WPE_PATH_SIZE];
 int fd = -1, err;

 memset(o, 0, sizeof *o);
 write_set_path(o, path);
 if (WPE_FMT_WHOLE(temp, "%s%s", path, WRITE_RECORD_TEMP_SUFFIX) != WPE_FMT_OK)
  return(write_own_failed(o, ENAMETOOLONG, 0));
 err = write_record_temp_make(temp, &fd);
 if (err != 0)
  return(write_own_failed(o, err, err == EEXIST));
 err = write_record_put(fd, bytes, len, flush);
 if (err == 0 && rename(temp, path) != 0)
  err = errno;
 if (err != 0)
 {
  (void)unlink(temp);
  return(write_own_failed(o, err, 0));
 }
 if (flush)
  write_record_sync_folder(path);
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/** write_record_may_grow - Is the open file a record of the user's own that only this name leads to?  Return: 0, or an errno. */
static int write_record_may_grow(int fd, off_t *size)
{
 struct stat st;

 if (fstat(fd, &st) != 0)
  return(errno);
 if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_nlink != 1 || (st.st_mode & (S_IWGRP | S_IWOTH)))
  return(EPERM);
 *size = st.st_size;
 return(0);
}

/** write_record_add_bytes - Add the bytes with one write; what a short one left is taken away again.  Return: 0, or an errno. */
static int write_record_add_bytes(int fd, const char *bytes, size_t len, off_t size)
{
 ssize_t put;
 int err = 0;

 do
  put = write(fd, bytes, len);
 while (put < 0 && errno == EINTR);
 if (put == (ssize_t)len)
  return(0);
 err = put < 0 ? errno : ENOSPC;
 if (put > 0 && ftruncate(fd, size) != 0)
  return(errno);
 return(err);
}

/** wpe_write_record_open - A record that is there, open for adding only (we_write.h). */
int wpe_write_record_open(const char *path)
{
 return(open(path, O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
}

/**
 * wpe_write_record_add - Add bytes behind a record that is there (we_write.h).
 *
 * What the user gets: what the editor learns while something of his is at work
 * is on the disk at once, a line at a time, and an editor that is killed in
 * between leaves every line it had written.
 */
int wpe_write_record_add(const char *path, const char *bytes, size_t len, int flush, WpeWriteOutcome *o)
{
 off_t size = 0;
 int fd, err;

 memset(o, 0, sizeof *o);
 write_set_path(o, path);
 fd = wpe_write_record_open(path);
 if (fd < 0)
  return(write_own_failed(o, errno, 0));
 err = write_record_may_grow(fd, &size);
 if (err == 0)
  err = write_record_add_bytes(fd, bytes, len, size);
 if (err == 0 && flush && wpe_platform_fsync(fd) != 0)
  err = errno;
 close(fd);
 if (err != 0)
  return(write_own_failed(o, err, 0));
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/**
 * wpe_write_record_folder - Make the folder a record goes in, private to the user.
 * @path: the folder; its parent is a folder of the editor's own.
 * Return: 0 when it is there and is the user's own folder (not a link, not
 * another user's), else -1.
 *
 * What the user gets: a record is never put in a folder another user or a
 * link made at its name.
 */
int wpe_write_record_folder(const char *path)
{
 struct stat st;

 if (mkdir(path, WRITE_OWN_DIR_MODE) != 0 && errno != EEXIST)
  return(-1);
 if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid())
  return(-1);
 return(0);
}

/**
 * wpe_write_record_remove - Take away a record, or what a killed write left of one.
 * @path: the name; only a regular file of this user is removed, never a link.
 *
 * What the user gets: a record whose check is over is gone, and a name that
 * is something else is never deleted.
 */
void wpe_write_record_remove(const char *path)
{
 struct stat st;

 if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid())
  (void)unlink(path);
}

/**
 * wpe_write_record_is_leftover - Is a name one a killed write of a record left?
 * @name: a directory entry. Return: 1 when it ends in the temporary suffix.
 */
int wpe_write_record_is_leftover(const char *name)
{
 size_t nl = strlen(name), tl = strlen(WRITE_RECORD_TEMP_SUFFIX);

 return(nl > tl && strcmp(name + nl - tl, WRITE_RECORD_TEMP_SUFFIX) == 0);
}

/* The mode a folder made for a hook's new file is asked with: the user's umask takes its share. */
#define WRITE_FOLDER_MODE 0777
#define WRITE_FOLDER_PRIVATE_MODE 0700

/**
 * write_folder_enter - Open the folder named @comp below an open folder, never through a link.
 * @fd: the open folder; @comp: one component.
 * Return: the descriptor, for names in the folder only, or -1.  One that may be gone through and not read (another
 * user's /home) is entered where the system can.
 */
static int write_folder_enter(int fd, const char *comp)
{
 return(openat(fd, comp, WPE_PLATFORM_FOLDER_WAY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
}

/**
 * write_folder_path_add - Append one component to the path of the folders made so far.
 * @path/@sz: the path, "" at first; @comp/@len: the component.
 * Return: 0, or -1 when it does not fit.
 */
static int write_folder_path_add(char *path, size_t sz, const char *comp, size_t len)
{
 size_t have = strlen(path);

 if (have + (have ? 1 : 0) + len + 1 > sz)
  return(-1);
 if (have)
  path[have++] = '/';
 memcpy(path + have, comp, len);
 path[have + len] = '\0';
 return(0);
}

/**
 * write_folder_step - Make one component of a folder path, or find it there.
 * @fd: the open folder it goes in; @comp: its name; @so_far: the path of the component below the root;
 * @made/@n_made/@max: the record of the folders made.
 * Return: the descriptor of the folder, or -1 with errno set.
 */
static int write_folder_step(int fd, const char *comp, const char *so_far, char made[][WPE_PATH_SIZE], int *n_made, int max,
                             mode_t mode)
{
 if (mkdirat(fd, comp, mode) == 0)
 {
  if (*n_made >= max || wpe_path_copy(made[*n_made], WPE_PATH_SIZE, so_far) != 0)
  {
   (void)unlinkat(fd, comp, AT_REMOVEDIR);
   errno = ENOSPC;
   return(-1);
  }
  (*n_made)++;
 }
 else if (errno != EEXIST)
  return(-1);
 return(write_folder_enter(fd, comp));
}

/**
 * wpe_write_folders_make - Make the folders a new file of a hook's change goes into, and say which were new.
 * @rootfd: the workspace's folder, open; @rel_dir: the folders below it ("gen/new"); @made/@n_made/@max:
 * receive the path of each folder this call made, in the order made, and how many.
 * Return: 0 when the folder is there (and every one of its parts is a folder, not a link), else -1 with
 * errno set; the folders made before a failure are in @made.
 *
 * What the user gets: a file a formatter made in a folder that is not there yet can be applied, and when
 * the apply is undone the folders it made go too (wpe_write_folders_remove), so nothing stays behind.
 */
static int write_folders_make_mode(int rootfd, const char *rel_dir, char made[][WPE_PATH_SIZE], int *n_made, int max,
                                   mode_t mode)
{
 char comp[WPE_PATH_SIZE], so_far[WPE_PATH_SIZE];
 const char *p = rel_dir, *end;
 int fd = dup(rootfd), next;

 if (fd < 0)
  return(-1);
 so_far[0] = '\0';
 while (*p)
 {
  end = strchr(p, '/');
  if (!end)
   end = p + strlen(p);
  if (end == p || (size_t)(end - p) >= sizeof comp || write_folder_path_add(so_far, sizeof so_far, p, (size_t)(end - p)) != 0)
  {
   close(fd);
   errno = EINVAL;
   return(-1);
  }
  memcpy(comp, p, (size_t)(end - p));
  comp[end - p] = '\0';
  next = write_folder_step(fd, comp, so_far, made, n_made, max, mode);
  close(fd);
  if (next < 0)
   return(-1);
  fd = next;
  p = *end ? end + 1 : end;
 }
 close(fd);
 return(0);
}

int wpe_write_folders_make(int rootfd, const char *rel_dir, char made[][WPE_PATH_SIZE], int *n_made, int max)
{
 return(write_folders_make_mode(rootfd, rel_dir, made, n_made, max, WRITE_FOLDER_MODE));
}

/**
 * wpe_write_folders_make_private - As wpe_write_folders_make, each folder made for the owner alone (0700).
 *
 * What the user gets: a folder a revert makes again is never open to others before it wears the bits it
 * had; where those are not known it stays 0700.
 */
int wpe_write_folders_make_private(int rootfd, const char *rel_dir, char made[][WPE_PATH_SIZE], int *n_made, int max)
{
 return(write_folders_make_mode(rootfd, rel_dir, made, n_made, max, WRITE_FOLDER_PRIVATE_MODE));
}

/**
 * wpe_write_folder_open - Open a folder below an open folder, one component at a time, never through a link.
 * @rootfd: the workspace's folder, open; @rel_dir: the folders below it ("gen/new"), "" for @rootfd itself.
 * Return: the descriptor (the caller closes it), or -1 with errno set: ELOOP or ENOTDIR for a part that is a
 * link or not a folder, ENOENT for one that is not there.
 *
 * What the user gets: the folder a hook's file is written into is the one the editor judged, and the
 * write then goes through this descriptor (wpe_write_restore_text_at), the way the folders were made.
 */
int wpe_write_folder_open(int rootfd, const char *rel_dir)
{
 int by_link;

 return(wpe_seen_folder_below(rootfd, rel_dir, strlen(rel_dir), O_RDONLY, &by_link));
}

/**
 * wpe_write_unlink_at - Take away a file named in an open folder, never what a link there leads to.
 * @dirfd: the folder, open; @leaf: the name in it (no slash).
 * Return: 0 when the name is gone (it may not have been there), -1 with errno set.
 *
 * What the user gets: an apply that is put back removes a file it made through the folder it opened and
 * judged, so a folder swapped for a link meanwhile is not followed.
 */
int wpe_write_unlink_at(int dirfd, const char *leaf)
{
 if (unlinkat(dirfd, leaf, 0) != 0 && errno != ENOENT)
  return(-1);
 return(0);
}

/**
 * wpe_write_link_at - Make @leaf in the open folder @dirfd a link to @text, in one step.
 *
 * What the user gets: the name is never empty.  An editor killed here leaves the link that stood there, or the new one.
 * Return: 0, or -1 with errno, and what stood there stays.
 */
int wpe_write_link_at(int dirfd, const char *leaf, const char *text)
{
 char aside[sizeof WPE_WRITE_LINK_ASIDE + 24];
 int why;

 WPE_FMT_SHOWN(aside, WPE_WRITE_LINK_ASIDE, (long)getpid());
 if (symlinkat(text, dirfd, aside) != 0)
  return(-1);
 if (renameat(dirfd, aside, dirfd, leaf) == 0)
  return(0);
 why = errno;
 (void)wpe_write_unlink_at(dirfd, aside);
 errno = why;
 return(-1);
}

/** write_has_accent - Does a name hold a byte beyond ASCII, which one disk can take for one that another tells apart? */
static int write_has_accent(const char *name)
{
 while (*name && (unsigned char)*name < 0x80)
  name++;
 return(*name != '\0');
}

/**
 * write_spelled_now - How a folder spells the entry that @leaf leads to.
 * @dirfd: the folder, open; @out/@n: receive the name when it is not @leaf.
 * Return: 1 when the folder has another spelling, 0 when it has @leaf itself, no such entry, or cannot be read.
 */
static int write_spelled_now(int dirfd, const char *leaf, char *out, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_AT(WPE_READ_ASK_FOLDER("the folder of a file put back"), dirfd);
 WpeReadOutcome o;
 DIR *d = wpe_read_folder(".", &ask, &o);
 struct dirent *e;
 int accent = write_has_accent(leaf), other = 0;

 while (d && (e = readdir(d)) != NULL)
 {
  if (strcmp(e->d_name, leaf) == 0)
  {
   other = 0;
   break;
  }
  if ((strcasecmp(e->d_name, leaf) == 0 || (accent && write_has_accent(e->d_name))) && wpe_seen_one_entry(dirfd, e->d_name, leaf) &&
      wpe_path_copy(out, n, e->d_name) == 0)
   other = 1;
 }
 if (d)
  closedir(d);
 return(other);
}

/** The names of the folder looked at last, ordered: files put back come in the order of their folders. */
typedef struct { char dir[WPE_PATH_SIZE]; char **name; int n, cap, read; } WriteNames;

/** write_name_cmp - Two names, for qsort and bsearch. */
static int write_name_cmp(const void *a, const void *b)
{
 return(strcmp(*(char *const *)a, *(char *const *)b));
}

/** write_names_free - Let go of a folder's names. */
static void write_names_free(WriteNames *w)
{
 int i;

 for (i = 0; i < w->n; i++)
  free(w->name[i]);
 free(w->name);
 w->name = NULL;
 w->n = w->cap = w->read = 0;
}

/** write_names_read - Hold the names of the open folder @dirfd, whose path is @dir, unless they are held. */
static void write_names_read(WriteNames *w, int dirfd, const char *dir)
{
 WpeReadAsk ask = WPE_READ_ASK_AT(WPE_READ_ASK_FOLDER("the folder of a file put back"), dirfd);
 WpeReadOutcome o;
 struct dirent *e;
 DIR *d;

 if (w->read && strcmp(w->dir, dir) == 0)
  return;
 write_names_free(w);
 if (wpe_path_copy(w->dir, sizeof w->dir, dir) != 0 || !(d = wpe_read_folder(".", &ask, &o)))
  return;
 w->read = 1;
 while ((e = readdir(d)) != NULL)
 {
  if (w->n == w->cap)
  {
   char **more = realloc(w->name, (size_t)(w->cap ? w->cap * 2 : 64) * sizeof *more);

   if (!more)
    break;
   w->name = more;
   w->cap = w->cap ? w->cap * 2 : 64;
  }
  if ((w->name[w->n] = strdup(e->d_name)) != NULL)
   w->n++;
 }
 closedir(d);
 if (w->n > 1)
  qsort(w->name, (size_t)w->n, sizeof *w->name, write_name_cmp);
}

/** write_spell_leaf - Make the folder @dirfd, whose path is @dir, spell the entry @leaf leads to as @leaf. */
static void write_spell_leaf(WriteNames *w, int dirfd, const char *dir, const char *leaf)
{
 char now[WPE_PATH_SIZE];

 write_names_read(w, dirfd, dir);
 if (w->n > 0 && bsearch(&leaf, w->name, (size_t)w->n, sizeof *w->name, write_name_cmp))
  return;
 if (write_spelled_now(dirfd, leaf, now, sizeof now))
  (void)renameat(dirfd, now, dirfd, leaf);
}

/* One folder is held for each depth, so a folder is not read again after one below it; the deepest share the last. */
#define WRITE_SPELL_DEPTHS 16

/** write_spell_below - wpe_write_spell_below for one path; the folders it shares with the path before, @done, are spelled. */
static void write_spell_below(WriteNames *held, int rootfd, const char *rel, const char *done)
{
 char dir[WPE_PATH_SIZE], leaf[WPE_PATH_SIZE];
 const char *at = rel, *p;
 int depth = 0;

 for (p = rel; *p && *p == *done; p++, done++)
  if (*p == '/')
  {
   at = p + 1;
   depth++;
  }

 while (*at)
 {
  size_t part = strcspn(at, "/");
  int fd;

  if (WPE_FMT_WHOLE(dir, "%.*s", (int)(at - rel), rel) != WPE_FMT_OK ||
      WPE_FMT_WHOLE(leaf, "%.*s", (int)part, at) != WPE_FMT_OK)
   return;
  fd = wpe_write_folder_open(rootfd, dir);
  if (fd < 0)
   return;
  write_spell_leaf(&held[depth < WRITE_SPELL_DEPTHS ? depth : WRITE_SPELL_DEPTHS - 1], fd, dir, leaf);
  close(fd);
  depth++;
  at += part + (at[part] == '/');
 }
}

/**
 * wpe_write_spell_below - Make each part of some paths below an open folder be spelled as it is given.
 * @rootfd: the folder, open; @rel/@n: the paths below it, which are there; they are put in order.
 *
 * What the user gets: on a disk that takes two spellings for one name (macOS), a file put back has the name he
 * gave it, in capitals and accents, and not the one the assistant's command wrote.  Where the disk tells the
 * two apart nothing is renamed.  One rename takes one entry from one spelling to the other, so no moment is
 * without the file; where the system does not do that (Linux, on such a disk) the other spelling stays, which
 * opens the same file.
 */
void wpe_write_spell_below(int rootfd, char **rel, int n)
{
 WriteNames *held = calloc(WRITE_SPELL_DEPTHS, sizeof *held);
 const char *done = "";
 int i;

 if (!held)
  return;
 if (n > 1)
  qsort(rel, (size_t)n, sizeof *rel, write_name_cmp);
 for (i = 0; i < n; i++)
 {
  write_spell_below(held, rootfd, rel[i], done);
  done = rel[i];
 }
 for (i = 0; i < WRITE_SPELL_DEPTHS; i++)
  write_names_free(&held[i]);
 free(held);
}

/**
 * wpe_write_folders_remove - Take away the folders wpe_write_folders_make made, deepest first.
 * @rootfd: the workspace's folder, open; @made/@n: what the make recorded.
 * Return: how many were removed.  A folder that is not empty any more, or no longer there, is left.
 *
 * What the user gets: an apply that is put back leaves no new folder behind, and a folder that has
 * meanwhile received a file of the user's is never emptied.
 */
int wpe_write_folders_remove(int rootfd, char made[][WPE_PATH_SIZE], int n)
{
 int i, gone = 0;

 for (i = n - 1; i >= 0; i--)
 {
  char parent[WPE_PATH_SIZE];
  const char *slash = strrchr(made[i], '/'), *name = slash ? slash + 1 : made[i];
  char *comp, *save;
  int fd = dup(rootfd), next;

  if (fd < 0)
   continue;
  if (slash && (size_t)(slash - made[i]) < sizeof parent)
  {
   memcpy(parent, made[i], (size_t)(slash - made[i]));
   parent[slash - made[i]] = '\0';
   for (comp = strtok_r(parent, "/", &save); comp && fd >= 0; comp = strtok_r(NULL, "/", &save))
   {
    next = write_folder_enter(fd, comp);
    close(fd);
    fd = next;
   }
  }
  if (fd >= 0 && unlinkat(fd, name, AT_REMOVEDIR) == 0)
   gone++;
  if (fd >= 0)
   close(fd);
 }
 return(gone);
}

/** write_way_parts - How many folders the absolute path @dir names: the most that may have to be made for it. */
static int write_way_parts(const char *dir)
{
 int n = 0;

 for (; *dir; dir++)
  n += *dir == '/';
 return(n);
}

/**
 * wpe_write_way_make - Make the folders a new file needs, when the folder it goes into is not there.
 * @file: the file, absolute, as it was resolved and judged; @way: receives what was made.
 * Return: 0 when the folder is there, or -1 with errno and nothing left behind.  After a 0 the caller ends @way with
 * wpe_write_way_keep or wpe_write_way_undo.
 *
 * What the user gets: a yes to a file in a folder that is not there makes both.  Each part of the way is entered
 * from the top and never through a link, so one put there after the question leads nowhere.
 */
int wpe_write_way_make(const char *file, WpeWriteWay *way)
{
 char dir[WPE_PATH_SIZE];
 const char *slash = strrchr(file, '/');
 struct stat st;
 int top, rc, why, parts;

 memset(way, 0, sizeof *way);
 if (file[0] != '/' || slash == file)
  return(0);
 if ((size_t)(slash - file) >= sizeof dir)
 {
  errno = ENAMETOOLONG;
  return(-1);
 }
 memcpy(dir, file, (size_t)(slash - file));
 dir[slash - file] = '\0';
 if (lstat(dir, &st) == 0 || errno != ENOENT)
  return(0);                               /* the write itself says what is wrong there */
 parts = write_way_parts(dir);
 if (!(way->made = calloc((size_t)parts, sizeof *way->made)))
  return(-1);
 top = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 rc = top < 0 ? -1 : wpe_write_folders_make(top, dir + 1, way->made, &way->n, parts);
 why = errno;
 if (top >= 0)
  close(top);
 if (rc != 0)
  wpe_write_way_undo(way);
 errno = why;
 return(rc);
}

/** wpe_write_way_keep - The file is written: the folders made for it stay. */
void wpe_write_way_keep(WpeWriteWay *way)
{
 free(way->made);
 memset(way, 0, sizeof *way);
}

/** wpe_write_way_undo - The file was not written: the folders made for it go, those still empty. */
void wpe_write_way_undo(WpeWriteWay *way)
{
 int top = way->n > 0 ? open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;

 if (top >= 0)
 {
  (void)wpe_write_folders_remove(top, way->made, way->n);
  close(top);
 }
 wpe_write_way_keep(way);
}

/**
 * write_named_copy_aim - What a text or a stream the user named is for.
 * @aim: receives it.
 *
 * A file the user named for a list or a text (an options file, a project, the
 * AI transcript) is a copy: the name is followed as Save follows it, the
 * file is cut only after its bits are read, and a setuid, setgid or sticky
 * bit it had is taken off, never given back, because the new content is not
 * the program that was there.
 */
static void write_named_copy_aim(WriteAim *aim)
{
 write_aim_make(aim, WRITE_AIM_COPY, NULL, &write_replaced_as_copy, WRITE_OPEN_NAMED);
}

/**
 * wpe_write_text - Create or replace a file with a string, judged.
 * @path: the file; @text: the bytes; @o: receives the outcome, with the path.
 * Return: 0 when written, else -1.
 *
 * What the user gets: the file the user named is written the way a Save
 * writes it (opened without cutting it, bits read from the file itself, cut
 * only then, errors named by their reason), but as a copy: over a setgid or
 * sticky file of the user's the text drops the bit, and when the system
 * refuses to drop it the outcome says the file keeps it (file_stays).
 */
int wpe_write_text(const char *path, const char *text, WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;

 write_source_text(&s, text, strlen(text));
 write_named_copy_aim(&aim);
 write_run(&s, path, 0, &aim, o);
 return(o->status == WPE_WRITE_WRITTEN ? 0 : -1);
}

/** The name of a file written aside: beside its target, the process and a number. */
#define WRITE_ASIDE_MARK ".xwpe-new."
#define WRITE_ASIDE_FMT "%s" WRITE_ASIDE_MARK "%ld.%d"
/** A side file kept because it is the only whole copy of a text the file did
    not take: its own kind of name, which the sweep never removes. */
#define WRITE_KEPT_MARK ".xwpe-kept."
#define WRITE_KEPT_FMT "%s" WRITE_KEPT_MARK "%ld.%d"
/** A side file younger than this many seconds may belong to an editor in a
    container or on another host, whose process cannot be asked about. */
#define WRITE_ASIDE_MIN_AGE 600
/** What the name parser says for a kept copy: a kind of its own, no process. */
#define WRITE_ASIDE_KEPT_KIND (-2)
/** The most links followed to find the file a name leads to. */
#define WRITE_ASIDE_HOPS 40
/** The most a process number a side file's name may hold (past it, not ours). */
#define WRITE_ASIDE_PID_MAX 100000000000LL
/** The permission bits an aside file takes from the file it will replace. */
#define WRITE_ASIDE_MODE_BITS 0777
/** The mode an aside file has from its first byte: the user's alone. */
#define WRITE_ASIDE_FIRST_MODE 0600
/** How many names are tried when the one wanted stands already. */
#define WRITE_ASIDE_TRIES 100
/** The most bytes of an old file kept to put it back in place after a failed write. */
#define WRITE_ASIDE_KEEP_MAX ((size_t)1024 * 1024)

/**
 * write_aside_failed - Say that nothing was written, and why.
 * @a: the aside file (taken away when it exists); @err: the system's reason;
 * @o: receives the outcome, naming the file the user asked for.
 *
 * The file was never touched, so the sentence the user reads names it and
 * the reason, and says nothing about a file cut short.
 */
static void write_aside_failed(WpeWriteAside *a, int err, WpeWriteOutcome *o)
{
 if (a->made)
  (void)unlink(a->aside);
 a->made = 0;
 if (a->fd >= 0)
  (void)close(a->fd);
 a->fd = -1;
 free(a->old);
 a->old = NULL;
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 o->err = err ? err : EIO;
 write_set_path(o, a->path);
}

/**
 * write_aside_all - Write every byte of a text to a descriptor.
 * @fd: the file; @text: the bytes (a string); @len: how many.
 * Return: 0, or the system's reason.
 */
static int write_aside_all(int fd, const char *text, size_t len)
{
 while (len > 0)
 {
  ssize_t put = write(fd, text, len);

  if (put < 0)
  {
   if (errno == EINTR)
    continue;
   return(errno);
  }
  text += put;
  len -= (size_t)put;
 }
 return(0);
}

/**
 * write_aside_open - Make the aside file as a new file of the user's alone.
 * @a: receives the name; @text: the bytes; @err: receives the reason.
 * Return: the descriptor (the text is in it, on disk), or -1.
 *
 * O_EXCL and O_NOFOLLOW: a link or a file at the name is never written
 * through, another name is taken when one stands, and the mode is 0600 from
 * the first byte, so the options are never readable by others for a moment.
 */
static int write_aside_open(WpeWriteAside *a, const char *text, int *err)
{
 int fd = -1, k;

 for (k = 0; k < WRITE_ASIDE_TRIES; k++)
 {
  if (WPE_FMT_WHOLE(a->aside, WRITE_ASIDE_FMT, a->target, (long)getpid(), k) != WPE_FMT_OK)
  {
   *err = ENAMETOOLONG;
   return(-1);
  }
  fd = open(a->aside, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, WRITE_ASIDE_FIRST_MODE);
  if (fd >= 0 || errno != EEXIST)
   break;
 }
 if (fd < 0)
 {
  *err = errno;
  return(-1);
 }
 a->made = 1;
 *err = write_aside_all(fd, text, strlen(text));
 if (*err == 0 && wpe_platform_fsync(fd) != 0)
  *err = errno;
 if (*err != 0)
 {
  (void)close(fd);
  return(-1);
 }
 return(fd);
}

/**
 * write_aside_chain - Where a name leads, as a write would find it.
 * @path: the name; @out/@n: receive the place.
 * Return: 0, or -1 when the links lead round or the place is too long.
 *
 * A link is followed as the make does, relative targets from the link's own
 * folder, to the file at its end; a link whose target does not exist yet
 * leads to the place the target will be made, so a dotfiles link written
 * before its target saves into the target.
 */
static int write_aside_chain(const char *path, char *out, size_t n)
{
 char cur[WPE_PATH_SIZE], link[WPE_PATH_SIZE], next[WPE_PATH_SIZE];
 struct stat st;
 int hops;

 if (WPE_FMT_WHOLE(cur, "%s", path) != WPE_FMT_OK)
  return(-1);
 for (hops = 0; hops < WRITE_ASIDE_HOPS; hops++)
 {
  ssize_t len;
  const char *slash;

  if (lstat(cur, &st) != 0 || !S_ISLNK(st.st_mode))
  {
   if (wpe_fmt_whole(out, n, "%s", cur) != WPE_FMT_OK)
    return(-1);
   return(0);
  }
  len = readlink(cur, link, sizeof link - 1);
  if (len <= 0)
   return(-1);
  link[len] = '\0';
  slash = strrchr(cur, '/');
  if (link[0] == '/' || slash == NULL)
  {
   if (WPE_FMT_WHOLE(cur, "%s", link) != WPE_FMT_OK)
    return(-1);
  }
  else
  {
   /* A relative target is made from the link's own folder, in a second
      buffer: the folder is part of the name it is printed into. */
   if (WPE_FMT_WHOLE(next, "%.*s/%s", (int)(slash - cur), cur, link) != WPE_FMT_OK ||
       WPE_FMT_WHOLE(cur, "%s", next) != WPE_FMT_OK)
    return(-1);
  }
 }
 return(-1);
}

/**
 * write_aside_resolve - Find the file the aside file will replace.
 * @a: holds the path, receives the target; @flags: WPE_WRITE_NOFOLLOW to refuse a link.
 * @o: receives the outcome when the answer is no.
 * Return: 0, or -1.
 *
 * A link at the name: the aside file goes beside the link's target and
 * replaces the target, so the link lives and nothing is cut.
 */
static int write_aside_resolve(WpeWriteAside *a, int flags, WpeWriteOutcome *o)
{
 struct stat st;

 if (lstat(a->path, &st) == 0 && S_ISLNK(st.st_mode) && (flags & WPE_WRITE_NOFOLLOW))
 {
  write_aside_failed(a, EPERM, o);
  o->replaced_by_link = 1;
  return(-1);
 }
 if (write_aside_chain(a->path, a->target, sizeof a->target) != 0)
 {
  write_aside_failed(a, ENAMETOOLONG, o);
  return(-1);
 }
 return(0);
}

/**
 * write_aside_old_fits - Can the old bytes of a file written in place be kept?
 * @path: the file; @st: what it is.
 * Return: 0, or the reason.
 *
 * Asked before the text goes anywhere, so a save that could not be taken back
 * is refused while the file is as it was.
 */
static int write_aside_old_fits(const char *path, const struct stat *st)
{
 if (st->st_size > (off_t)WRITE_ASIDE_KEEP_MAX)
  return(EFBIG);
 if (access(path, R_OK) != 0)
  return(errno);
 return(0);
}

/**
 * write_aside_keep_old - Keep the old bytes of a file that is written in place.
 * @a: receives them; @fd: the file, open for the write, judged and at its start.
 * Return: 0, or the reason.
 *
 * A file with another name too, or another user's, cannot be replaced by a
 * rename; it is written in place, and these bytes put it back if that fails.
 * They are read from the descriptor that is written, just before the write: a
 * file that took the name meanwhile never lends its bytes, and what another
 * program wrote into this one since the save began comes back too.
 */
static int write_aside_keep_old(WpeWriteAside *a, int fd)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_BOUNDED("file kept", WRITE_ASIDE_KEEP_MAX);
 WpeReadOutcome why;
 size_t len = 0;
 char *bytes = wpe_read_text_fd(fd, &ask, &len, &why);

 if (bytes == NULL)
  return(why.why == WPE_READ_TOO_LARGE ? EFBIG : EIO);
 a->old = bytes;
 a->old_len = len;
 return(0);
}

/** wpe_write_aside_make - See we_write.h. */
int wpe_write_aside_make(WpeWriteAside *a, const char *path, int flags, const char *text,
                         WpeWriteOutcome *o)
{
 struct stat old;
 WriteModeTarget mt;
 int fd, err = 0, have;

 memset(a, 0, sizeof *a);
 a->fd = -1;
 if (WPE_FMT_WHOLE(a->path, "%s", path) != WPE_FMT_OK)
 {
  memset(o, 0, sizeof *o);
  o->status = WPE_WRITE_FAILED;
  o->err = ENAMETOOLONG;
  write_set_path(o, path);
  return(-1);
 }
 if (write_aside_resolve(a, flags, o) != 0)
  return(-1);
 have = stat(a->target, &old) == 0;
 if (wpe_seen_look_name(a->target, 0, &a->looked) != 0)
  wpe_seen_forget(&a->looked);
 if (have && access(a->target, W_OK) != 0)
 {
  write_aside_failed(a, errno, o);
  return(-1);
 }
 wpe_write_guard_enter();
 fd = write_aside_open(a, text, &err);
 wpe_write_guard_leave();
 if (fd < 0)
 {
  write_aside_failed(a, err, o);
  return(-1);
 }
 a->fd = fd;
 a->existed = have;
 if (have && S_ISREG(old.st_mode))
 {
  /* The old file's mode and group go to the side file before the rename: a
     file of mode 0660 and group users stays so.  Where the group cannot be
     given back, or the file has another name too or is another user's, a
     rename would change what the file is: it is written in place. */
  memset(&mt, 0, sizeof mt);
  mt.how = WRITE_MODE_BY_FD;
  mt.fd = fd;
  (void)write_mode_set(&mt, old.st_mode & WRITE_ASIDE_MODE_BITS);
  a->in_place = old.st_nlink > 1 || old.st_uid != geteuid() ||
                (fchown(fd, (uid_t)-1, old.st_gid) != 0 && old.st_gid != getegid());
  if (a->in_place)
   err = write_aside_old_fits(a->target, &old);
 }
 if (err != 0)
 {
  write_aside_failed(a, err, o);
  return(-1);
 }
 return(0);
}

/**
 * write_own_aside_leaf - May a file of ours take the place of what is at @path?
 * @path: the name; @o: receives the refusal.
 * Return: 0 when nothing is there or a regular file of this user, else -1.
 */
static int write_own_aside_leaf(const char *path, WpeWriteOutcome *o)
{
 struct stat st;

 if (lstat(path, &st) != 0)
  return(errno == ENOENT ? 0 : write_own_failed(o, errno, 0));
 if (!S_ISREG(st.st_mode))
  return(write_own_failed(o, EEXIST, 1));
 if (st.st_uid != geteuid())
  return(write_own_failed(o, EPERM, 1));
 return(0);
}

/** wpe_write_own_aside_make - See we_write.h. */
int wpe_write_own_aside_make(WpeWriteAside *a, WpeOwnKind kind, const char *leaf, const char *text,
                             WpeWriteOutcome *o)
{
 WpeOwnDir d;
 WriteModeTarget mt;
 int err = 0;

 memset(a, 0, sizeof *a);
 memset(o, 0, sizeof *o);
 a->fd = -1;
 if (!write_own_leaf_ok(leaf))
  return(write_own_failed(o, EINVAL, 0));
 if (wpe_own_dir(kind, NULL, WPE_OWN_MAKE, &d, o) != 0)
  return(-1);
 o->status = WPE_WRITE_FAILED;
 if (wpe_path_join(a->path, sizeof a->path, d.path, leaf) != 0 ||
     wpe_path_join(a->target, sizeof a->target, d.path, leaf) != 0)
  return(write_own_failed(o, ENAMETOOLONG, 0));
 write_set_path(o, a->path);
 if (write_own_aside_leaf(a->path, o) != 0)
  return(-1);
 wpe_write_guard_enter();
 a->fd = write_aside_open(a, text, &err);
 if (a->fd >= 0)
 {
  /* 0600 also under a umask that takes the user's own bits away */
  memset(&mt, 0, sizeof mt);
  mt.how = WRITE_MODE_BY_FD;
  mt.fd = a->fd;
  if (write_mode_set(&mt, WRITE_ASIDE_FIRST_MODE) != 0)
   err = errno;
 }
 wpe_write_guard_leave();
 if (a->fd < 0 || err != 0)
 {
  write_aside_failed(a, err, o);
  return(-1);
 }
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/** wpe_write_own_aside_commit - See we_write.h. */
int wpe_write_own_aside_commit(WpeWriteAside *a, WpeWriteOutcome *o)
{
 memset(o, 0, sizeof *o);
 if (!a->made)
 {
  o->status = WPE_WRITE_FAILED;
  o->err = EINVAL;
  return(-1);
 }
 if (rename(a->aside, a->target) != 0)
 {
  write_aside_failed(a, errno, o);
  return(-1);
 }
 a->made = 0;
 wpe_write_aside_drop(a);
 o->status = WPE_WRITE_WRITTEN;
 write_set_path(o, a->path);
 return(0);
}

static int write_aside_reserve(int fd, off_t have, size_t want);

/**
 * write_aside_put_back - Give a file its old bytes and its old size again.
 * @fd: the file; @old, @old_len: its old bytes, none when none of them was
 * touched; @size: its old size.
 *
 * What the user gets: after a save that failed, as much of the old file as the
 * disk still takes.  The side file holds the new text whatever this answers,
 * so the callers keep the reason of the save and not this one.
 * Return: 0, or the system's reason for the step that failed.
 */
static int write_aside_put_back(int fd, const char *old, size_t old_len, off_t size)
{
 size_t at = 0;
 ssize_t put;

 while (at < old_len)
 {
  put = pwrite(fd, old + at, old_len - at, (off_t)at);
  if (put > 0)
   at += (size_t)put;
  else if (put == 0)
   return(EIO);
  else if (errno != EINTR)
   return(errno);
 }
 if (ftruncate(fd, size) != 0)
  return(errno);
 return(0);
}

/**
 * write_aside_open_looked - Open the file for a write in place, if it is still the one that was looked at.
 * @a: the aside file; its swapped is set when another file has the name now. @err: receives the reason.
 * Return: the descriptor, or -1.
 *
 * What the user gets: in a folder others write in, a file they put under the
 * name between the look and the write, or a link to a file of his, does not
 * get the text; and a pipe there does not stop the editor.
 */
static int write_aside_open_looked(WpeWriteAside *a, int *err)
{
 WpeSeen now;
 int fd = open(a->target, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

 if (fd < 0)
 {
  *err = errno;
  if (wpe_seen_look_name(a->target, 0, &now) == 0 && wpe_seen_judge(&a->looked, &now) == WPE_SEEN_OTHER)
   a->swapped = 1;
  return(-1);
 }
 wpe_seen_look_fd(fd, &now);
 if (wpe_seen_judge(&a->looked, &now) != WPE_SEEN_OTHER)
  return(fd);
 (void)close(fd);
 a->swapped = 1;
 *err = WPE_WRITE_REPLACED_ERR;
 return(-1);
}

/**
 * write_aside_in_place - Put the text into the file itself, never losing it.
 * @a: the aside file, whole and synced; @text: the bytes.
 * Return: 0, or the reason.
 *
 * The side file already holds the whole new text, so nothing is lost if this
 * fails.  The room is taken first, the bytes are written over the old ones
 * without cutting the file, and the file is cut to its length at the end.
 * A failure puts the old bytes back as far as it can.
 */
static int write_aside_in_place(WpeWriteAside *a, const char *text)
{
 size_t len = strlen(text);
 struct stat st;
 off_t at;
 int fd, err = 0;

 fd = write_aside_open_looked(a, &err);
 if (fd < 0)
  return(err);
 err = write_aside_keep_old(a, fd);
 if (err != 0)
 {
  (void)close(fd);
  return(err);
 }
 if (fstat(fd, &st) != 0)
 {
  err = errno;
  (void)close(fd);
  return(err);
 }
 /* The room first: not one old byte is touched before the file can hold the
    new text whole. */
 if ((off_t)len > st.st_size)
  err = write_aside_reserve(fd, st.st_size, len);
 if (err != 0)
 {
  /* The zeros that were written past the old end go again: the file is as it was. */
  if ((off_t)len > st.st_size)
   (void)write_aside_put_back(fd, NULL, 0, st.st_size);
  (void)close(fd);
  return(err);
 }
 for (at = 0; err == 0 && (size_t)at < len; )
 {
  ssize_t put = pwrite(fd, text + at, len - (size_t)at, at);

  if (put < 0 && errno != EINTR)
   err = errno;
  else if (put > 0)
   at += put;
 }
 if (err == 0 && ftruncate(fd, (off_t)len) != 0)
  err = errno;
 if (err == 0 && wpe_platform_fsync(fd) != 0)
  err = errno;
 if (err != 0)
  (void)write_aside_put_back(fd, a->old, a->old_len, (off_t)a->old_len);
 (void)close(fd);
 return(err);
}

/**
 * write_aside_reserve - Make room in a file for more bytes than it holds.
 * @fd: the file; @have: its size; @want: the size the new text needs.
 * Return: 0, or the system's reason.
 *
 * posix_fallocate where the file system has it; where it does not, zeros
 * are written past the old end, which takes the room all the same and
 * touches no old byte.
 */
static int write_aside_reserve(int fd, off_t have, size_t want)
{
 static const char zeros[512];
 off_t at = have;
#ifdef HAVE_POSIX_FALLOCATE
 int err = posix_fallocate(fd, 0, (off_t)want);

 if (err == 0 || err == ENOSPC || err == EDQUOT || err == EFBIG)
  return(err);
#endif
 /* No such call here, or the file system does not take it: the zeros take the room. */
 while ((size_t)at < want)
 {
  size_t chunk = want - (size_t)at;
  ssize_t put;

  if (chunk > sizeof zeros)
   chunk = sizeof zeros;
  put = pwrite(fd, zeros, chunk, at);
  if (put < 0 && errno != EINTR)
   return(errno);
  if (put > 0)
   at += put;
 }
 return(0);
}

/**
 * write_aside_rename_unfit - Does this failure of a rename mean "write in place"?
 * @err: the reason.
 */
static int write_aside_rename_unfit(int err)
{
 return(err == EBUSY || err == EXDEV || err == EPERM || err == EACCES || err == ETXTBSY);
}

/**
 * write_rename_noreplace - Rename @from to @to in one step that fails when @to exists.
 * @from, @to: the two names.
 * Return: 0, or -1 with errno; EEXIST when @to is there already.
 *
 * Two editors can have the same process number on one folder (two containers), so a name that
 * was free at a check can be taken before the rename: a plain rename would then put the
 * other's kept copy, the only whole copy of a text, in the bin.  renameat2 with RENAME_NOREPLACE
 * refuses to replace; where the file system does not take it, a hard link and an unlink of the
 * old name refuse the same way.  Only where the file system has no hard links (vfat, some FUSE)
 * is it an lstat and a rename, which leaves the narrow gap it always had.  The same ladder as
 * fileop_rename_noreplace_at in we_fileop.c, which sits above this owner and cannot be asked.
 */
static int write_rename_noreplace(const char *from, const char *to)
{
 struct stat st;

#if defined(HAVE_RENAMEAT2_NOREPLACE)
 if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
  return(0);
 if (errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP && errno != ENOTSUP)
  return(-1);
#endif
 if (link(from, to) == 0)
 {
  (void)unlink(from);               /* both names hold the file; the old one staying is not a loss */
  return(0);
 }
 if (errno != EPERM && errno != EOPNOTSUPP && errno != ENOTSUP && errno != EMLINK && errno != ENOSYS)
  return(-1);
 if (lstat(to, &st) == 0)
 {
  errno = EEXIST;
  return(-1);
 }
 if (errno != ENOENT)
  return(-1);
 return(rename(from, to));
}

/**
 * write_aside_name_kept - Give the side file the name of a kept copy.
 * @a: the aside file; its name becomes the kept name.
 * Return: 0, or -1 when no kept name could be made (the name stays).
 *
 * Done before the first byte of a write in place goes over the old text, so
 * that at no moment the only whole copy of the new text has a name the sweep
 * may take; it is taken away again when the write is whole.
 */
static int write_aside_name_kept(WpeWriteAside *a)
{
 char kept[WPE_PATH_SIZE];
 int k;

 for (k = 0; k < WRITE_ASIDE_TRIES; k++)
 {
  if (WPE_FMT_WHOLE(kept, WRITE_KEPT_FMT, a->target, (long)getpid(), k) != WPE_FMT_OK)
   return(-1);
  if (write_rename_noreplace(a->aside, kept) != 0)
   continue;                           /* the name is taken, or could not be made: the next one */
  if (WPE_FMT_WHOLE(a->aside, "%s", kept) != WPE_FMT_OK)
   return(-1);
  a->is_kept = 1;
  return(0);
 }
 return(-1);
}

/**
 * write_aside_keep - A commit failed: keep the side file, whole, under a name of its own.
 * @a: the aside file; @err: the reason; @o: receives the outcome.
 *
 * What the user gets: the new text is never lost.  The side file is the only
 * whole copy, so it is renamed to the kept kind of name, which the sweep never
 * removes, and a->kept names it for the box.
 */
static void write_aside_keep(WpeWriteAside *a, int err, WpeWriteOutcome *o)
{
 a->kept[0] = '\0';
 if (a->made && !a->is_kept)
  (void)write_aside_name_kept(a);
 if (a->made && WPE_FMT_WHOLE(a->kept, "%s", a->aside) != WPE_FMT_OK)
  a->kept[0] = '\0';
 a->made = 0;
 if (a->fd >= 0)
  (void)close(a->fd);
 a->fd = -1;
 free(a->old);
 a->old = NULL;
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 o->err = err ? err : EIO;
 o->swapped = a->swapped;
 write_set_path(o, a->path);
}

/** wpe_write_aside_commit - See we_write.h. */
int wpe_write_aside_commit(WpeWriteAside *a, const char *text, WpeWriteOutcome *o)
{
 int err = 0;

 WriteModeTarget mt;

 if (!a->made)
  return(-1);
 wpe_write_guard_enter();
 if (!a->in_place)
 {
  if (!a->existed && a->fd >= 0)
  {
   /* (the mode is set through the descriptor, which is closed before the rename
      so the close is not seen under the name the file then has) */
   /* A new file gets 0666 less the umask, as any program's; only a file
      that existed keeps its mode.  The side file was 0600 until now. */
   mode_t um = umask(0);

   (void)umask(um);
   memset(&mt, 0, sizeof mt);
   mt.how = WRITE_MODE_BY_FD;
   mt.fd = a->fd;
   (void)write_mode_set(&mt, WRITE_NEW_FILE_MODE & ~um);
  }
  if (a->fd >= 0)
   (void)close(a->fd);
  a->fd = -1;
  if (rename(a->aside, a->target) != 0)
  {
   err = errno;
   /* A mount point, another file system, a file it may not replace: the
      file is written in place, the side file being the whole copy. */
   if (a->existed && write_aside_rename_unfit(err))
   {
    a->in_place = 1;
    err = 0;
   }
  }
 }
 if (a->in_place)
 {
  /* The only whole copy gets its kept name before one old byte is touched,
     and loses it when the write is whole. */
  err = (a->is_kept || write_aside_name_kept(a) == 0) ? 0 : EEXIST;
  if (err == 0)
   err = write_aside_in_place(a, text);
 }
 wpe_write_guard_leave();
 if (err != 0)
 {
  write_aside_keep(a, err, o);
  return(-1);
 }
 if (a->in_place)
  (void)unlink(a->aside);
 a->made = 0;
 if (a->fd >= 0)
  (void)close(a->fd);
 a->fd = -1;
 free(a->old);
 a->old = NULL;
 if (wpe_seen_look_name(a->target, 1, &a->written) != 0)
  wpe_seen_forget(&a->written);
 return(0);
}

/**
 * write_aside_pid_of - The process a side file's name says made it.
 * @leaf: a name in the folder; @base: the file's own name.
 * Return: the process number, or -1 when the name is none of ours.
 *
 * A side file is "<name>.xwpe-new.<pid>.<number>", all digits after the mark.
 */
static long long write_aside_pid_of(const char *leaf, const char *base)
{
 size_t n = strlen(base);
 const char *p;
 long long pid = 0;

 size_t mark = strlen(WRITE_ASIDE_MARK);
 int kept = 0;

 if (strncmp(leaf, base, n) != 0)
  return(-1);
 if (strncmp(leaf + n, WRITE_KEPT_MARK, strlen(WRITE_KEPT_MARK)) == 0)
 {
  kept = 1;
  mark = strlen(WRITE_KEPT_MARK);
 }
 else if (strncmp(leaf + n, WRITE_ASIDE_MARK, mark) != 0)
  return(-1);
 p = leaf + n + mark;
 if (!isdigit((unsigned char)*p))
  return(-1);
 while (isdigit((unsigned char)*p) && pid < WRITE_ASIDE_PID_MAX)
  pid = pid * 10 + (*p++ - '0');
 if (*p++ != '.' || !isdigit((unsigned char)*p))
  return(-1);
 while (isdigit((unsigned char)*p))
  p++;
 if (*p != '\0')
  return(-1);
 return(kept ? WRITE_ASIDE_KEPT_KIND : pid);
}

/**
 * write_aside_sweep_name - Remove one side file if the editor that made it has ended.
 * @full: its path; @pid: the process its name gives; @alive: asks whether a process is there.
 *
 * Only a regular file of this user goes, and none of the last minutes: that one may be an editor's in a
 * container or on another host, whose process cannot be asked about.
 */
static void write_aside_sweep_name(const char *full, long long pid, int (*alive)(long long pid))
{
 struct stat st;

 if (pid < 0 || pid == (long long)getpid() || alive(pid))
  return;
 if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid())
  return;
 if (time(NULL) - st.st_mtime < WRITE_ASIDE_MIN_AGE)
  return;
 (void)unlink(full);
}

/** wpe_write_own_aside_sweep - See we_write.h. */
void wpe_write_own_aside_sweep(WpeOwnKind kind, const char *lead, int (*alive)(long long pid))
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("side files");
 WpeReadOutcome why;
 WpeWriteOutcome o;
 WpeOwnDir own;
 struct dirent *e;
 DIR *d;

 if (wpe_own_dir(kind, NULL, WPE_OWN_LOOK, &own, &o) != 0)
  return;
 d = wpe_read_folder(own.path, &ask, &why);
 if (d == NULL)
  return;
 while ((e = readdir(d)) != NULL)
 {
  const char *mark = strstr(e->d_name, WRITE_ASIDE_MARK);
  char base[WPE_NAME_SIZE], full[WPE_PATH_SIZE];

  if (mark == NULL || strncmp(e->d_name, lead, strlen(lead)) != 0)
   continue;
  if (WPE_FMT_WHOLE(base, "%.*s", (int)(mark - e->d_name), e->d_name) != WPE_FMT_OK ||
      wpe_path_join(full, sizeof full, own.path, e->d_name) != 0)
   continue;
  write_aside_sweep_name(full, write_aside_pid_of(e->d_name, base), alive);
 }
 closedir(d);
}

/**
 * write_aside_sweep_one - Sweep the side files beside one file.
 * @path: the file; @alive: asks whether a process is there; @kept/@kn:
 * receive the first kept copy's path; @found: counts the kept copies.
 */
static void write_aside_sweep_one(const char *path, int (*alive)(long long pid),
                                  char *kept, size_t kn, int *found)
{
 char dir[WPE_PATH_SIZE], full[WPE_PATH_SIZE];
 const char *slash = strrchr(path, '/'), *base = (slash ? slash + 1 : path);
 struct dirent *e;
 WpeReadAsk ask = WPE_READ_ASK_FOLDER("side files");
 WpeReadOutcome why;
 DIR *d;
 int dlen = (slash == NULL) ? 0 : (int)(slash - path);
 const char *top = (slash == NULL) ? "." : "/";
 size_t blen = strlen(base);

 if (dlen == 0)
 {
  if (WPE_FMT_WHOLE(dir, "%s", top) != WPE_FMT_OK)
   return;
 }
 else if (WPE_FMT_WHOLE(dir, "%.*s", dlen, path) != WPE_FMT_OK)
  return;
 d = wpe_read_folder(dir, &ask, &why);
 if (d == NULL)
  return;
 while ((e = readdir(d)) != NULL)
 {
  long long pid = write_aside_pid_of(e->d_name, base);

  if (WPE_FMT_WHOLE(full, "%s/%s", dir, e->d_name) != WPE_FMT_OK)
   continue;
  if (pid == WRITE_ASIDE_KEPT_KIND)
  {
   /* The only whole copy of a text the file did not take: never removed,
      said at the start. */
   if (*found == 0 && kept != NULL)
    if (wpe_fmt_whole(kept, kn, "%s", full) != WPE_FMT_OK)
     kept[0] = '\0';
   (*found)++;
   continue;
  }
  write_aside_sweep_name(full, pid, alive);
 }
 (void)blen;
 closedir(d);
}

/** wpe_write_aside_sweep - See we_write.h. */
int wpe_write_aside_sweep(const char *path, int (*alive)(long long pid), char *kept, size_t kn)
{
 char target[WPE_PATH_SIZE];
 int found = 0;

 if (kept != NULL && kn > 0)
  kept[0] = '\0';
 write_aside_sweep_one(path, alive, kept, kn, &found);
 /* A link: the side file of a save went beside the file it leads to. */
 if (write_aside_chain(path, target, sizeof target) == 0 && strcmp(target, path) != 0)
  write_aside_sweep_one(target, alive, kept, kn, &found);
 return(found);
}

/** wpe_write_aside_drop - See we_write.h. */
void wpe_write_aside_drop(WpeWriteAside *a)
{
 if (a->made)
  (void)unlink(a->aside);
 a->made = 0;
 if (a->fd >= 0)
  (void)close(a->fd);
 a->fd = -1;
 free(a->old);
 a->old = NULL;
}

/**
 * write_stream_read_back - Record the special bits a stream's file still has.
 * @t: the target of the stream, open; @o: receives file_stays.
 *
 * Read from the open file after the nine-bit call that was to take its
 * special bits off.  This is only the list of bits to check: a system may
 * clear a bit when the text is written (FreeBSD, NetBSD and macOS for a user
 * who is not root), and the user may change the file's mode while the stream
 * is open.  write_stream_confirm_stays reads the file again at the close and
 * keeps only the bits it still has; the sentence names those and no others.
 */
static void write_stream_read_back(const WriteTarget *t, WpeWriteOutcome *o)
{
 struct stat unused;

 write_read_back_stays(t->fd, t, &unused, 0, &o->file_stays);
}

/**
 * write_stream_confirm_stays - Keep, of the bits a stream's file was found to
 * keep at the open, only those it has when the stream ends.
 * @fp: the stream, still open; @o: holds file_stays from the open.
 *
 * What the user gets: "written, but it keeps the sticky bit" is said only of
 * a bit that is on the file when the last byte is in, never of one the system
 * or the user took off in between.  When the file cannot be read, nothing is
 * said: a bit is never claimed to stay on a guess.
 */
static void write_stream_confirm_stays(FILE *fp, WpeWriteOutcome *o)
{
 struct stat now;

 if (o->file_stays.lost == 0)
  return;
 if (fstat(fileno(fp), &now) != 0)
 {
  memset(&o->file_stays, 0, sizeof o->file_stays);
  return;
 }
 o->file_stays.lost &= now.st_mode & WRITE_SPECIAL_BITS;
 if (o->file_stays.lost == 0)
  memset(&o->file_stays, 0, sizeof o->file_stays);
}

/**
 * wpe_write_stream_open_flags - wpe_write_stream_open with a policy for a link at the name.
 * @path, @o: as for wpe_write_stream_open; @flags: WPE_WRITE_NOFOLLOW to
 * refuse a link at the end of @path, or 0 to follow it as a Save does.
 * Return: the stream, or NULL (the outcome says why; a refused link has
 * o->replaced_by_link set).
 *
 * What the user gets: a file that a folder you did not make can name (the
 * ./xwperc of a cloned project, its project list) is never written through a
 * link a repository committed there.
 */
FILE *wpe_write_stream_open_flags(const char *path, int flags, WpeWriteOutcome *o)
{
 return(wpe_write_stream_open_own(path, flags, NULL, NULL, o));
}

/**
 * write_stream_kind - What a stream written into a file is for.
 * @own: the identity of the file the caller holds, or NULL.
 * Return: a save of that file when the caller holds one, else a copy.
 *
 * A save is what makes the owner compare the file at the name with the
 * caller's (write_purpose_for_target); a copy never compares.  With nothing
 * held a project list or an options file stays a copy of what was there, as
 * it always was, and not a replace: no special bit is kept for it.
 */
static WriteAimKind write_stream_kind(const WpeFileIdentity *own)
{
 if (own != NULL && own->known)
  return(WRITE_AIM_SAVE);
 return(WRITE_AIM_COPY);
}

/**
 * write_stream_policy - What a stream does when the name leads to another file.
 * @own: the file the caller holds, or NULL; @asked: the file the user said
 * Yes about, or NULL on the first pass; @accepted: room for the policy.
 * Return: the policy: a copy when nothing is held, a stop to ask on the first
 * pass, and, after a Yes, the file the user was asked about and no other.
 */
static const WriteReplacedPolicy *write_stream_policy(const WpeFileIdentity *own,
                                                      const WpeFileIdentity *asked,
                                                      WriteReplacedPolicy *accepted)
{
 if (own == NULL || !own->known)
  return(&write_replaced_as_copy);
 if (asked == NULL)
  return(&write_replaced_ask);
 accepted->how = WRITE_REPLACED_ACCEPTED;
 accepted->asked = *asked;
 return(accepted);
}

/**
 * wpe_write_stream_open_own - wpe_write_stream_open_flags for a file the caller holds.
 * @path, @flags, @o: as for wpe_write_stream_open_flags; @own: the file the
 * caller read or wrote last (the open project's), or NULL or not known for a
 * file it holds none of; @asked: the file the user said Yes about, or NULL.
 * Return: the stream, or NULL (the outcome says why).
 *
 * What the user gets: a project list is never poured into another project's
 * file because a checkout, a rename or a link changed what the name leads
 * to.  When the file at the name is not the one held, nothing is opened or
 * cut: the first pass (@asked NULL) sets o->ask_overwrite with the file in
 * o->asked, and the caller asks the user and, on Yes, calls again with that
 * identity in @asked.  A replacement that is a program, another user's file
 * or not a regular file is refused (o->other_file), and a third file that took
 * the name while the box was up is refused (o->changed_while_asked).  With
 * nothing held it is the plain stream face.
 *
 * It is a Save in the owner's terms, but the stream never gives special bits
 * back (only write_run_finish does): a bit the file had is taken off at the
 * open, as for a copy, and file_stays says so, so t.keep is cleared here.
 */
FILE *wpe_write_stream_open_own(const char *path, int flags, const WpeFileIdentity *own,
                                const WpeFileIdentity *asked, WpeWriteOutcome *o)
{
 WriteSource s;
 WriteAim aim;
 WriteTarget t;
 WriteBackup bk;
 WriteReplacedPolicy accepted;
 const WriteReplacedPolicy *policy = write_stream_policy(own, asked, &accepted);

 /* the policy is built before the outcome is cleared: a caller that kept
    the file it asked about in the outcome of the first pass still names it */
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 write_set_path(o, path);
 write_source_text(&s, "", 0);
 write_aim_make(&aim, write_stream_kind(own), own, policy, write_open_how_of(flags));
 wpe_write_guard_enter();
 if (write_run_open(&s, path, 0, &aim, &t, &bk, o) != 0)
 {
  wpe_write_guard_leave();
  return(NULL);
 }
 t.keep = 0;
 write_stream_read_back(&t, o);
 o->status = WPE_WRITE_WRITTEN;
 return(t.fp);
}

/** wpe_write_judge_own - See we_write.h. */
int wpe_write_judge_own(const char *path, int flags, const WpeFileIdentity *own,
                        const WpeFileIdentity *asked, WpeWriteOutcome *o)
{
 WriteAim aim;
 WriteSource s;
 WriteTarget t;
 WriteReplacedPolicy accepted;
 const WriteReplacedPolicy *policy = write_stream_policy(own, asked, &accepted);
 int err, created;

 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 write_set_path(o, path);
 write_source_text(&s, "", 0);
 write_aim_make(&aim, write_stream_kind(own), own, policy, write_open_how_of(flags));
 err = write_target_open(path, &s, &aim, &t, o);
 if (err != 0)
 {
  o->err = write_open_failure(path, &aim, err, o);
  return(-1);
 }
 created = t.created;
 if (t.purpose == WRITE_PURPOSE_REPLACED && aim.replaced.how != WRITE_REPLACED_AS_COPY &&
     !write_replaced_may_go_on(&t, &aim.replaced, o))
 {
  fclose(t.fp);
  if (created)
   (void)unlink(path);
  return(-1);
 }
 fclose(t.fp);
 if (created)
  (void)unlink(path);
 o->status = WPE_WRITE_WRITTEN;
 return(0);
}

/**
 * wpe_write_stream_open - Create or replace a file the caller prints into.
 * @path: the file; @o: receives the outcome, with the path.
 * Return: the stream, or NULL when the file could not be opened (the outcome
 * is FAILED and says why).
 *
 * For a list of unknown length (the project's lines, the options): the user
 * who names a folder that refuses the file hears the system's reason instead
 * of a guess.  The file is opened and cut the way a Save does it
 * (write_run_open), as a copy of what was there, so a setgid or sticky bit on
 * the old file is taken off before the first byte, and a link at the name is
 * followed as Save follows it.  The caller must end with
 * wpe_write_stream_close and read its result; the file size limit is ignored
 * until then, so a full limit is a failed outcome and not the end of the
 * editor.
 */
FILE *wpe_write_stream_open(const char *path, WpeWriteOutcome *o)
{
 return(wpe_write_stream_open_flags(path, 0, o));
}

/**
 * write_stream_take_written - Record the file a stream wrote, from its own descriptor.
 * @fp: the stream, still open; @o: receives written.
 *
 * What the user gets: the holder that asked for the write (the open project)
 * finds its own file unchanged at its next read, and asks nothing about a
 * file the editor itself just wrote.  The record is made after the last byte
 * and before the close, from the descriptor and never from the name (a name
 * swapped meanwhile must not become the holder's file), and forgotten when
 * the object is not a regular file.  After a failed flush the file is cut
 * short and still that object, so it is taken too.
 */
static void write_stream_take_written(FILE *fp, WpeWriteOutcome *o)
{
 WpeSeen final;

 if (wpe_seen_look_fd(fileno(fp), &final) != 0)
 {
  wpe_seen_forget(&o->written);
  return;
 }
 write_look_after_text(&o->written, -1, &final);
}

/**
 * wpe_write_stream_close - End a stream of wpe_write_stream_open, judged.
 * @fp: the stream, closed here; @o: the outcome of the open, updated, with
 * the file that was written in o->written (the descriptor's own look).
 * Return: 0 when every byte reached the file, else -1.
 *
 * The file was emptied when it was opened, so a failure here leaves it cut
 * short: the outcome says so (no backup copy exists for a stream), and the
 * sentence the user reads says the file may be cut short.  When the stream
 * worked, the special bits the open found the file keeping are read again
 * from the file before it is closed (write_stream_confirm_stays).
 */
int wpe_write_stream_close(FILE *fp, WpeWriteOutcome *o)
{
 int err = 0;

 if (fflush(fp) != 0)
  err = write_error_number(errno);
 if (err == 0 && ferror(fp))
  err = EIO;
 if (err == 0)
  write_stream_confirm_stays(fp, o);
 write_stream_take_written(fp, o);
 if (fclose(fp) != 0 && err == 0)
  err = write_error_number(errno);
 wpe_write_guard_leave();
 if (err == 0)
  return(0);
 o->status = WPE_WRITE_FAILED;
 o->err = err;
 o->restore_err = ENOENT;
 o->bak_path[0] = '\0';
 return(-1);
}

/* --- the one message ------------------------------------------------------ */

/**
 * write_then_text - The sentence that says what is kept after a failure.
 * @o: the outcome; @then: what the caller keeps.
 * Return: a constant sentence, or "" when @then has none to say.
 */
static const char *write_then_text(const WpeWriteOutcome *o, WpeWriteThen then, char *buf,
                                   size_t n)
{
 switch (then)
 {
 case WPE_WRITE_THEN_NAME_KEPT:
  if (o->keep_name[0] != '\0')
  {
   snprintf(buf, n, "The window keeps its name %s.", write_base_name(o->keep_name));
   return(buf);
  }
  return("Your text is still in the window.");
 case WPE_WRITE_THEN_NO_BUILD:
  return("The build was not started.");
 case WPE_WRITE_THEN_NO_PRINT:
  return("Nothing was printed.");
 case WPE_WRITE_THEN_NO_PROJECT:
  return("No project was created.");
 case WPE_WRITE_THEN_PROJECT_KEPT:
  return("The project list is still in its window.");
 case WPE_WRITE_THEN_NO_OPTIONS:
  return("The options were not saved.");
 case WPE_WRITE_THEN_USER_KEYS_STAY:
  return("Your own settings (hook, engine command, endpoints, dial) are still in it; "
         "take them out before you share the file.");
 case WPE_WRITE_THEN_NOTHING_MORE:
  return("");
 case WPE_WRITE_THEN_NOTHING_SAVED:
  return("Nothing was saved.");
 case WPE_WRITE_THEN_KEY_NOT:
  return("The settings were saved, the key was not.");
 case WPE_WRITE_THEN_KEPT:
 default:
  return("Your text is still in the window.");
 }
}

/** Room for "the setuid, setgid and sticky bits were not kept: <reason>". */
#define WRITE_BITS_CLAUSE_MAX (WPE_PATH_SIZE + 128)

/**
 * write_bits_clause - Name the special bits a file did not keep, and why.
 * @out, @n: the room; @k: what was not kept.
 *
 * "the setgid bit was not kept: this user is not in group 12", with no
 * capital and no full stop, so the one sentence of a save and the one of a
 * failed save's restore can each carry it in their own place.
 */
static void write_bits_clause(char *out, size_t n, const WpeModeKept *k)
{
 char words[64], reason[WPE_PATH_SIZE];
 int several = ((k->lost & (k->lost - 1)) != 0);

 wpe_write_bits_words(words, sizeof words, k->lost);
 wpe_write_bits_reason(reason, sizeof reason, k);
 if (k->unsure)
  snprintf(out, n, "the %s may not have been kept: %s", words, reason);
 else
  snprintf(out, n, "the %s %s not kept: %s", words, several ? "were" : "was", reason);
}

/**
 * write_stays_clause - Name the special bits a copy still has, and why.
 * @out, @n: the room; @k: what stayed (lost) and the errno that refused to
 * drop it (err).
 *
 * "it keeps the sticky bit: Operation not permitted", with no capital and no
 * full stop, so it sits where the lost clause sits.  A bit that stayed with
 * no refused call says the system would not take it off.
 */
static void write_stays_clause(char *out, size_t n, const WpeModeKept *k)
{
 char words[64];
 int several = ((k->lost & (k->lost - 1)) != 0);
 const char *none = (several ? "the system did not take them off" : "the system did not take it off");

 wpe_write_bits_words(words, sizeof words, k->lost);
 snprintf(out, n, "it keeps the %s: %s", words, k->err != 0 ? strerror(k->err) : none);
}

/**
 * write_written_bits_clause - What a save that worked says about the special
 * bits of its file, or "" when there is nothing to say.
 * @out, @n: the room; @o: the outcome of a write that was WRITTEN.
 *
 * A Save says which bit it could not give back; a copy says which bit it
 * could not take off.  A write is one or the other, never both.
 */
static void write_written_bits_clause(char *out, size_t n, const WpeWriteOutcome *o)
{
 out[0] = '\0';
 if (o->file_kept.lost != 0)
  write_bits_clause(out, n, &o->file_kept);
 else if (o->file_stays.lost != 0)
  write_stays_clause(out, n, &o->file_stays);
}

/** Room for ", and the setuid and setgid bits it had are off". */
#define WRITE_OFF_CLAUSE_MAX 96

/**
 * write_bits_off_clause - Name the special bits a failed write left off a
 * file that had them.
 * @out, @n: the room; @off: the bits, as write_bits_found_off read them.
 *
 * ", and the setgid bit it had is off", or "" when there is none to name, so
 * the sentence of a failed write with no backup can end with it.  Said only
 * of bits read back from the file.
 */
static void write_bits_off_clause(char *out, size_t n, mode_t off)
{
 char words[64];
 int several = ((off & (off - 1)) != 0);

 out[0] = '\0';
 if (off == 0)
  return;
 wpe_write_bits_words(words, sizeof words, off);
 snprintf(out, n, ", and the %s it had %s off", words, several ? "are" : "is");
}

/**
 * write_kind_words - What a file that is not regular is called to the user.
 * @o: the outcome with not_regular set.
 * Return: "a terminal", "a pipe", "a socket", "a device", or the generic
 * list when the kind is not known.
 */
static const char *write_kind_words(const WpeWriteOutcome *o)
{
 if (o->not_regular_tty)
  return("a terminal");
 switch (o->not_regular_kind)
 {
 case S_IFIFO:
  return("a pipe");
 case S_IFSOCK:
  return("a socket");
 case S_IFCHR:
 case S_IFBLK:
  return("a device");
 default:
  return("a device, a terminal or a pipe");
 }
}

/** The room for the clause that says why a file not proven to be the window's is not asked about. */
#define WRITE_UNSURE_CLAUSE_MAX 96

/**
 * write_unsure_clause - The reason a file that may have been replaced is not asked about.
 * @out, @n: the room; @o: the outcome (unsure set).
 * Return: @out: ", and it has a setuid, setgid or sticky bit", ", and it belongs to
 * another user", ", and it is not a regular file", or "" when the user was
 * simply not asked because no one could be.
 *
 * Gives the user the reason Save As is the only way out of a file the editor
 * cannot tell from the one it read, and that is a program or another user's.
 */
static const char *write_unsure_clause(char *out, size_t n, const WpeWriteOutcome *o)
{
 const char *why = "";

 if (o->unsure_why == WPE_UNSURE_SPECIAL_BITS)
  why = ", and it has a setuid, setgid or sticky bit";
 else if (o->unsure_why == WPE_UNSURE_OTHER_OWNER)
  why = ", and it belongs to another user";
 else if (o->unsure_why == WPE_UNSURE_NOT_REGULAR)
  why = ", and it is not a regular file";
 snprintf(out, n, "%s", why);
 return(out);
}

/** write_link_sentence - The words of a write refused because a link was put at @path, or at a folder above it. */
static void write_link_sentence(const char *path, const WpeWriteOutcome *o, char *out, size_t n)
{
 if (o->way_is_a_link)
  (void)wpe_fmt_shown(out, n, "Cannot write %s: its place changed after the check, a folder on the way to it "
                      "is a link now.  Nothing was written.", path);
 else
  (void)wpe_fmt_shown(out, n, "Cannot write %s: a link has taken the name.  Nothing was written.", path);
}

/**
 * write_failed_head - The first sentence of a failed write.
 * @out, @n: the room; @o: the outcome.
 *
 * A read-only window, a backup copy that stopped and a restore that failed
 * each say what the user must know about the file on disk; a restore that
 * put the old content back but not a special bit says which bit, so the
 * user knows the program is no longer one; every other failure says the
 * path and the reason.
 */
static void write_failed_head(char *out, size_t n, const WpeWriteOutcome *o)
{
 const char *path = (o->path[0] != '\0' ? o->path : "the file");
 char bits[WRITE_BITS_CLAUSE_MAX], off[WRITE_OFF_CLAUSE_MAX], why[WRITE_UNSURE_CLAUSE_MAX];

 if (o->read_only)
  snprintf(out, n, "%s is read-only.", write_base_name(path));
 else if (o->no_place)
  snprintf(out, n, "Cannot write %s: the editor has no folder of its own for it (no home "
           "folder is known).  Nothing was written.", write_base_name(path));
 else if (o->planted)
  snprintf(out, n, "Cannot write %s: something that is not a copy of ours is in its place.  "
           "Nothing was written.", write_base_name(path));
 else if (o->not_regular)
  snprintf(out, n, "Cannot write %s: it is not a regular file (%s).  Nothing was written.", path,
           write_kind_words(o));
 else if (o->vanished)
  snprintf(out, n, "Cannot write %s: the file was removed after the check.  Nothing was "
           "written.", path);
 else if (o->way_is_a_link || o->replaced_by_link)
  write_link_sentence(path, o, out, n);
 else if (o->swapped && o->unsure)
  snprintf(out, n, "Cannot write %s: it may not be the file that was checked; it was changed or "
           "replaced since.  Nothing was written.", path);
 else if (o->swapped)
  snprintf(out, n, "Cannot write %s: it is not the file that was checked; another file has taken "
           "the name since.  Nothing was written.", path);
 else if (o->gained_name)
  snprintf(out, n, "Cannot write %s: the file gained another name after the check.  Nothing was "
           "written.", path);
 else if (o->other_file && o->changed_while_asked)
  snprintf(out, n, "Cannot write %s: the name changed again while you were being asked, and now "
           "leads to yet another file.  Nothing was written.  Use Save As to write your text "
           "over that file.", path);
 else if (o->other_file && o->unsure)
  snprintf(out, n, "Cannot write %s: it was changed or replaced since this window read it%s.  "
           "Nothing was written.  Use Save As to write your text over that file.", path,
           write_unsure_clause(why, sizeof why, o));
 else if (o->other_file)
  snprintf(out, n, "Cannot write %s: the name leads to a different file than the one this window "
           "read.  Nothing was written.  Use Save As to write your text over that file.",
           path);
 else if (o->kept_copy_target)
  snprintf(out, n, "Cannot write %s: it is a copy kept of your text and is not overwritten.  "
           "Nothing was written.", path);
 else if (o->old_text_changed)
  snprintf(out, n, "Cannot write %s: the file changed while it was checked.  Nothing was "
           "written.", path);
 else if (o->replaced)
  snprintf(out, n, "Cannot write %s: it was replaced by another file while it was being saved.  "
           "Nothing was written.", path);
 else if (o->backup_stopped)
  snprintf(out, n, "Cannot write %s: the backup copy stopped at %s; the file was not touched.",
           path, strerror(o->err));
 else if (o->restore_err != 0 && o->bak_path[0] != '\0')
  snprintf(out, n, "Cannot write %s: %s.  The file on disk may be cut short; its previous "
           "content is in %s.", path, strerror(o->err), o->bak_path);
 else if (o->restore_err != 0 && o->held_no_copy)
 {
  write_bits_off_clause(off, sizeof off, o->file_off);
  (void)wpe_fmt_shown(out, n, "Cannot write %s: %s.  The file on disk may be cut short; no backup "
                      "copy was needed, since the checkpoint holds the text the file had when the run "
                      "began and r puts it back%s.", path, strerror(o->err), off);
 }
 else if (o->restore_err != 0)
 {
  write_bits_off_clause(off, sizeof off, o->file_off);
  snprintf(out, n, "Cannot write %s: %s.  The file on disk may be cut short; no backup copy "
           "was made%s.", path, strerror(o->err), off);
 }
 else if (o->restore_kept.lost != 0)
 {
  write_bits_clause(bits, sizeof bits, &o->restore_kept);
  snprintf(out, n, "Cannot write %s: %s.  The file holds its previous content, but %s.", path,
           strerror(o->err), bits);
 }
 else
  snprintf(out, n, "Cannot write %s: %s.", path, strerror(o->err));
}

/**
 * write_other_file_is_not_a_save - Is the caller one that has no text of the
 * user's to write over another file?
 * @then: what the caller keeps.
 * Return: 1 for the assistant's write and for a revert, 0 for Save and the rest.
 * Such a caller also adds no "your text is still in the window" to a failure.
 *
 * "Use Save As to write your text over that file" is advice to a user who
 * has the text in a window.  The assistant's write and the revert have no
 * such text, so they say what happened and that nothing was changed.
 */
static int write_other_file_is_not_a_save(WpeWriteThen then)
{
 return(then == WPE_WRITE_THEN_NOTHING_MORE || then == WPE_WRITE_THEN_PUT_BACK);
}

/**
 * write_other_file_sentence - The sentence for a name that leads to another
 * file, for a caller that has no text to keep.
 * @out, @n: the room; @o: the outcome (other_file set); @then: the caller.
 *
 * A revert says "Cannot put back t.c: the name now leads to a different file
 * than the one the window shows.  Nothing was changed."; the assistant's write
 * says the same about writing, and, when the user had said Yes about one file
 * and the name changed again, says so.
 */
static void write_other_file_sentence(char *out, size_t n, const WpeWriteOutcome *o,
                                      WpeWriteThen then)
{
 const char *path = (o->path[0] != '\0' ? o->path : "the file");
 char why[WRITE_UNSURE_CLAUSE_MAX];

 if (then == WPE_WRITE_THEN_PUT_BACK && o->unsure)
  snprintf(out, n, "Cannot put back %s: it was changed or replaced since the window showed it%s.  "
           "Nothing was changed.", path, write_unsure_clause(why, sizeof why, o));
 else if (then == WPE_WRITE_THEN_PUT_BACK)
  snprintf(out, n, "Cannot put back %s: the name now leads to a different file than the one the "
           "window shows.  Nothing was changed.", path);
 else if (o->changed_while_asked)
  snprintf(out, n, "Cannot write %s: the name changed again while you were being asked, and now "
           "leads to yet another file.  Nothing was written.", path);
 else if (o->unsure)
  snprintf(out, n, "Cannot write %s: it was changed or replaced since the window showed it%s.  "
           "Nothing was written.", path, write_unsure_clause(why, sizeof why, o));
 else
  snprintf(out, n, "Cannot write %s: the name now leads to a different file than the one the "
           "window shows, and it is not a plain file of yours without a special bit.  Nothing "
           "was written.", path);
}

/**
 * wpe_write_replacement_refused_sentence - The refusal of a replaced file the owner would not write.
 * @path: the file now at the window's name; @unsure: 1 when it is not proven another file, only
 * touched since the window read it; @out, @n: the room.
 * Return: 1 with the owner's own sentence in @out when the file is not a plain file of the user's
 * own without a special bit, 0 with @out empty when the user may be asked about it.
 *
 * What the user gets: a caller that lets another program write the file (a hosted engine writes its
 * own files after the editor's yes) refuses the same replacement the editor's own write refuses,
 * with the same words, instead of asking about a program or another user's file that the editor
 * itself would never write.
 */
int wpe_write_replacement_refused_sentence(const char *path, int unsure, char *out, size_t n)
{
 WpeWriteOutcome o;
 struct stat st;

 if (n > 0)
  out[0] = '\0';
 if (wpe_write_replacement_may_be_asked(path))
  return(0);
 memset(&o, 0, sizeof o);
 (void)WPE_FMT_SHOWN(o.path, "%s", path);
 o.other_file = 1;
 o.unsure = unsure;
 o.err = WPE_WRITE_REPLACED_ERR;
 if (unsure && lstat(path, &st) == 0)
  o.unsure_why = write_replaced_refusal(&st);
 write_other_file_sentence(out, n, &o, WPE_WRITE_THEN_NOTHING_MORE);
 return(1);
}

/**
 * write_backup_why - The words for a backup that was not made.
 * @err: the outcome's backup_err.
 * Return: the system's words for an errno, or the sentence for a user's
 * SIMPLE_BACKUP_SUFFIX that is the assistant's ending.
 */
static const char *write_backup_why(int err)
{
 if (err == WPE_WRITE_BACKUP_SUFFIX_ERR)
  return("SIMPLE_BACKUP_SUFFIX is .ai-bak, which only the assistant's copy may end in");
 return(strerror(err));
}

/**
 * write_written_sentence - Say how a save that worked left the file, when
 * there is something to say.
 * @out, @n: the room; @o: the outcome.
 *
 * Two things can need saying, and one sentence says both so that neither
 * hides the other: a special bit the file did not keep (a setgid program
 * saved from the editor learns at once that it no longer is one, instead of
 * when it stops working) or, for a copy, one it could not take off (it keeps
 * the sticky bit of a file the user does not own), and the backup that could
 * not be made.  A save with neither says nothing, a copy that went
 * elsewhere says where, and a Save that had to make the file again (another
 * program removed it) says so.
 */
static void write_written_sentence(char *out, size_t n, const WpeWriteOutcome *o)
{
 const char *base = write_base_name(o->path);
 char bits[WRITE_BITS_CLAUSE_MAX];

 write_written_bits_clause(bits, sizeof bits, o);
 if (o->backup_err == 0 && bits[0] == '\0')
 {
  if (o->kept)
   snprintf(out, n, "%s's copy could not go beside the file (%s); it is in %s.", base,
            strerror(o->err), o->kept_path);
  else if (o->made_again)
   wpe_fmt_shown(out, n, "%s was gone from the disk: Save made it again.", base);
  return;
 }
 if (bits[0] == '\0')
 {
  snprintf(out, n, "%s written; no backup was made: %s.", base, write_backup_why(o->backup_err));
  return;
 }
 if (o->backup_err == 0)
  snprintf(out, n, "%s written, but %s.", base, bits);
 else
  snprintf(out, n, "%s written, but %s; no backup was made: %s.", base, bits,
           write_backup_why(o->backup_err));
}

/**
 * wpe_write_written_clause - What a save that worked could not keep, as a clause.
 * @out, @n: the room; @o: the outcome of a write that was WRITTEN.
 * Return: its length; 0 (and an empty @out) when the file kept everything.
 *
 * "the setgid bit was not kept: Operation not permitted", and, joined by a
 * semicolon, "no backup was made: Permission denied": the words a caller puts
 * after "written, but" when it says the news in its own sentence (the
 * assistant's result to the model) instead of the owner's.
 */
int wpe_write_written_clause(char *out, size_t n, const WpeWriteOutcome *o)
{
 size_t used = 0;

 if (n == 0)
  return(0);
 out[0] = '\0';
 if (o->status != WPE_WRITE_WRITTEN)
  return(0);
 write_written_bits_clause(out, n, o);
 used = strlen(out);
 if (o->backup_err != 0)
  (void)wpe_fmt_shown(out + used, n - used, "%sno backup was made: %s", used > 0 ? "; " : "",
                      write_backup_why(o->backup_err));
 return((int)strlen(out));
}

/* What a Save of a window with no file behind it says. */
#define WPE_WRITE_NOT_A_FILE_SENTENCE \
 "This window is not a file.  Use Save As to keep its text."

/**
 * wpe_write_window_set_not_a_file - Mark a window the editor writes itself as
 * having no file behind it.
 * @f: the window, just opened.
 *
 * What the user gets: the assistant's composer and pane never write their
 * text under their title, so a file the user has of that name is never
 * replaced, and no emergency or autosave copy is left beside it.
 */
void wpe_write_window_set_not_a_file(FENSTER *f)
{
 f->window_file_state = WRITE_WINDOW_LABEL;
}

/**
 * wpe_write_window_state_forget - Start a window with a file behind it and
 * nothing said about a pipe.
 * @f: the window, just allocated.
 *
 * What the user gets: a window that is made new never carries the state of
 * whatever memory it was given, so a file window is written under its name
 * and shows no pipe mark.  Also what a Save As that wrote does, because the
 * window is that file's from then on.
 */
void wpe_write_window_state_forget(FENSTER *f)
{
 f->window_file_state = WRITE_WINDOW_FILE;
 f->window_pipe_mark = WPE_PIPE_MARK_DONE;
 f->file_gen = 0;
 f->file_hash = 0;
 f->write_refused = 0;
}

/**
 * wpe_write_window_set_from_pipe - Say the window's text came from a pipe.
 * @f: the window, just opened.
 *
 * What the user gets: the window is never written under its title (that is
 * "63" or "stdin", not a file of his), its frame says "[pipe]", and Save As
 * is what F2 does until the text has a file of its own.
 */
void wpe_write_window_set_from_pipe(FENSTER *f)
{
 f->window_file_state = WRITE_WINDOW_FROM_PIPE;
 f->window_pipe_mark = WPE_PIPE_MARK_DONE;
}

/**
 * wpe_write_window_is_from_pipe - Did this window's text come from a pipe
 * and has it no file yet?
 * @f: the window.
 * Return: 1 for such a window, else 0.
 */
int wpe_write_window_is_from_pipe(const FENSTER *f)
{
 return(f->window_file_state == WRITE_WINDOW_FROM_PIPE);
}

/**
 * wpe_write_window_asks_at_close - Does closing this window, when it has
 * changed, ask whether to save it?
 * @f: the window.
 * Return: 1 for a file's window and for one from a pipe, else 0.
 *
 * What the user gets: a file asks "NOT saved" before it is lost, and so does
 * text that came from a pipe, because it is on no disk and cannot be had
 * again; a label the editor writes itself (the assistant's composer) never
 * asks.  The caller asks only for a window that has changed.
 */
int wpe_write_window_asks_at_close(const FENSTER *f)
{
 return(f->window_file_state != WRITE_WINDOW_LABEL);
}

/**
 * wpe_write_window_set_pipe_mark - Say how much of the pipe is in the window.
 * @f: a window from a pipe; @mark: the word its frame shows.
 */
void wpe_write_window_set_pipe_mark(FENSTER *f, WpePipeMark mark)
{
 f->window_pipe_mark = mark;
}

/**
 * wpe_write_window_pipe_mark - The word a window from a pipe shows.
 * @f: the window.
 * Return: the mark (WPE_PIPE_MARK_DONE for a window that is not from a pipe).
 */
WpePipeMark wpe_write_window_pipe_mark(const FENSTER *f)
{
 return((WpePipeMark)f->window_pipe_mark);
}

/**
 * wpe_write_window_test_from_pipe - Test seam: start a file window as one
 * read from a pipe.
 * @f: a file window, just opened.
 *
 * Only for the seam window-from-pipe, which lets a terminal row drive
 * Save As, the close question and the frame mark on a window that came from
 * an ordinary file: nothing else makes a window from a pipe until the
 * reader exists.  Without the word it does nothing.
 */
void wpe_write_window_test_from_pipe(FENSTER *f)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_WINDOW_FROM_PIPE) != 0)
  wpe_write_window_set_from_pipe(f);
}

/**
 * wpe_write_window_is_a_file - Does this window have a file behind it?
 * @f: the window.
 * Return: 0 for a window the editor writes itself, or one whose text came
 * from a pipe and was not yet saved as a file, else 1.
 */
int wpe_write_window_is_a_file(const FENSTER *f)
{
 return(f->window_file_state == WRITE_WINDOW_FILE ||
        f->window_file_state == WRITE_WINDOW_UNNAMED);
}

/**
 * wpe_write_window_set_unnamed - Say the window has no name of the user's yet.
 * @f: the window, just opened by File > New.
 *
 * What the user gets: the title "Noname" is a placeholder, not a file: a
 * quit, a close or a Save All never writes it, so two new windows cannot
 * write over each other.  Save As gives it a name and makes it a file's.
 */
void wpe_write_window_set_unnamed(FENSTER *f)
{
 f->window_file_state = WRITE_WINDOW_UNNAMED;
}

/**
 * wpe_write_window_has_no_name - Has this window no file of its own to write?
 * @f: the window.
 * Return: 1 for text that came from a pipe and for a window File > New made,
 * neither of which has a name to be written under, else 0.
 *
 * The one question the quit, the close and Save All ask before they write a
 * window: a window with no name keeps its text and is told to be given one.
 */
int wpe_write_window_has_no_name(const FENSTER *f)
{
 return(f->window_file_state == WRITE_WINDOW_FROM_PIPE ||
        f->window_file_state == WRITE_WINDOW_UNNAMED);
}

/**
 * wpe_write_sentence - The one sentence that tells the user how a write ended.
 * @out, @n: the room; @o: the outcome; @then: what the caller keeps.
 * Return: its length; 0 (and an empty @out) when there is nothing to say.
 *
 * A failure names the path and the reason and what is kept, so the user
 * knows whether the text is on disk and where it still is.  A save that
 * worked says something only when it made no backup or the file did not
 * keep a special bit it had, and then says both in one sentence.
 */
int wpe_write_sentence(char *out, size_t n, const WpeWriteOutcome *o, WpeWriteThen then)
{
 char head[WPE_WRITE_SENTENCE_MAX], name[WPE_PATH_SIZE + 64];

 if (n == 0)
  return(0);
 out[0] = '\0';
 if (o->not_a_file)
 {
  wpe_fmt_shown(out, n, "%s", WPE_WRITE_NOT_A_FILE_SENTENCE);
  return((int)strlen(out));
 }
 if (o->status == WPE_WRITE_DECLINED)
  return(0);
 if (o->status == WPE_WRITE_WRITTEN)
 {
  write_written_sentence(out, n, o);
  return((int)strlen(out));
 }
 if (o->other_file && write_other_file_is_not_a_save(then))
 {
  write_other_file_sentence(out, n, o, then);
  return((int)strlen(out));
 }
 if (o->asked_no_more)
  (void)WPE_FMT_SHOWN(head, "Cannot write %s: its folder is not answering and is asked no more.  "
                      "Use Save As into a folder of this machine.", write_base_name(o->path));
 else if (o->no_answer)
  (void)WPE_FMT_SHOWN(head, "Cannot write %s: its folder is not answering.  Nothing was written.",
                      write_base_name(o->path));
 else
  write_failed_head(head, sizeof head, o);
 if (write_other_file_is_not_a_save(then))
  snprintf(out, n, "%s", head);
 else
  snprintf(out, n, "%s  %s", head, write_then_text(o, then, name, sizeof name));
 return((int)strlen(out));
}

/**
 * wpe_write_say - Tell the user how a write ended: a box for a failure the
 * user asked for, the status row for a note on a save that worked.
 * @f: the window the user is in; @o: the outcome; @then: what the caller keeps.
 *
 * Says nothing while the editor is ending and saving its copies: nobody
 * can answer a box then.
 */
void wpe_write_say(FENSTER *f, const WpeWriteOutcome *o, WpeWriteThen then)
{
 char text[WPE_WRITE_SENTENCE_MAX];

#ifdef UNIX
 /* The editor is ending and writing its copies: nobody can answer a box,
    and the terminal may be gone.  The exit's report says what was kept. */
 if (e_emergency_save_running())
  return;
#endif
 if (wpe_write_sentence(text, sizeof text, o, then) == 0)
  return;
 if (o->status == WPE_WRITE_FAILED)
  e_message(0, text, f);
 else
  e_status_say_until_key(f, text);
}

/* --- what F2 and the commands call ---------------------------------------- */

/**
 * wpe_write_save - Save the window and tell the user how it went.
 * @f: the window; @then: what a failed save leaves (the text, or the name
 * Save As keeps); @keep_name: the name the window had before a Save As, or
 * NULL for a plain Save.
 * Return: the WpeWriteStatus: the caller keeps the window, the name or the
 * build running only on WPE_WRITE_WRITTEN.
 *
 * A Save As that writes back onto the file the window read (the same name,
 * or a hard link to it) is a Save, and the setgid program stays one; onto
 * any other file it is a copy and gives that file no special bit.  A plain
 * Save onto a name that now leads to another file asks (a plain file of the
 * same owner) or refuses, so it never writes into a file the window did not
 * read without the user knowing.
 */
int wpe_write_save(FENSTER *f, WpeWriteThen then, const char *keep_name)
{
 WpeWriteOutcome o;

 if (write_window_file(f, keep_name == NULL, &o) != 0 && keep_name != NULL)
  snprintf(o.keep_name, sizeof o.keep_name, "%s", keep_name);
 wpe_write_say(f, &o, then);
 return(o.status);
}

/**
 * e_save - Save a window: what F2, File > Save, Close and the builds call.
 * @f: the window.
 * Return: the WpeWriteStatus; WPE_WRITE_WRITTEN also for a window with
 * nothing to write.  Callers test the status, never a number.
 */
int e_save(FENSTER *f)
{
 return(wpe_write_save(f, WPE_WRITE_THEN_KEPT, NULL));
}

