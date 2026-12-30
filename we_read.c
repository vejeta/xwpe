/* we_read.c -- the one owner of reading a file or a folder by a name the
   editor did not choose (see we_read.h).

   The shape is the one the write owner and the names owner already use: look
   at the name, open without waiting and without taking a terminal, judge the
   descriptor before one byte is read, refuse what was not asked for, clear
   the non-blocking flag on a regular file.  A device node, a socket or a
   terminal is refused by its kind from the look, so it is never opened; only
   when the name changes between the look and the open is such an object
   opened, and then without waiting and without a controlling terminal, and
   refused before a byte is read.

   This file holds no sentence the user reads (we_path.c owns the words) and
   decides nothing about a refusal from an errno of one system: a link at the
   name is told by looking at the name again. */
#include "we_read.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

#include "we_far.h"
#define WPE_PLATFORM_WANTS_FOLDER_WAY   /* a folder that is only gone through (wpe_read_place_folder) */
#include "we_platform.h"
#include "we_testseam.h"

#define READ_FLAGS_BASE (O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)
#define READ_CHUNK      ((size_t)65536)   /* what one read asks for */

/* The load face (wpe_read_load_open). */
#define READ_SPELLING_STDIN         "/dev/stdin"
#define READ_SPELLING_DEV_FD        "/dev/fd/"
#define READ_SPELLING_PROC_FD       "/proc/self/fd/"
#define READ_NULL_DEVICE            "/dev/null"
#define READ_LOW_DESCRIPTORS        3        /* 0, 1 and 2: the standard ones stay occupied */
#define READ_NO_NUMBER              (-1)     /* a name that is no descriptor spelling */
#define READ_HUGE_NUMBER            1000000  /* a spelled number no descriptor can have */
#define READ_NUMBER_DIGITS_MAX      9


/**
 * ReadStarted - What the editor knows of one descriptor number it was started with.
 * @was_open: the number was open when the editor started.
 * @taken: the reader moved it, so it is no longer the start descriptor.
 * @ident: its device and number (unknown for a NetBSD or OpenBSD pipe, which
 * has neither, so no identity is asked of such a pipe).
 */
typedef struct {
 int   was_open;
 int   taken;
 WpeSeenIdent ident;
} ReadStarted;

static ReadStarted read_started[WPE_READ_STARTED_MAX];
static int         read_kept_fd = -1;      /* the data of descriptor 0, moved off it by the terminal backend */
static int         read_probe_known;       /* read_probe_ident is the device of an unnamed pipe here */
static WpeSeenIdent read_probe_ident;
static int         read_ends_told;         /* a pipe's writing end says O_WRONLY on this system */
static char      **read_own_fifos;         /* the FIFOs the editor made, by path */
static size_t      read_own_count;

/**
 * read_note_system - Record a refusal that came from the system.
 * @o: the outcome; @err: the errno.
 */
static void read_note_system(WpeReadOutcome *o, int err)
{
 o->why = WPE_READ_REFUSED_BY_SYSTEM;
 o->err = err;
}

/**
 * read_note_not_a_file - Record that something other than what was asked is there.
 * @o: the outcome; @kind: S_IFMT of what was found; @tty: a descriptor was
 * opened and it is a terminal; @folder: a folder was asked for.
 */
static void read_note_not_a_file(WpeReadOutcome *o, mode_t kind, int tty, int folder)
{
 o->why = WPE_READ_NOT_A_FILE;
 o->kind = kind & S_IFMT;
 o->tty = tty;
 o->want_folder = folder;
}

/**
 * read_note_stat - Keep what a look or an fstat said about the object.
 * @o: the outcome; @st: the stat.
 */
static void read_note_stat(WpeReadOutcome *o, const struct stat *st)
{
 o->size = st->st_size;
 o->mtime = st->st_mtime;
 o->mode = st->st_mode;
 o->uid = st->st_uid;
}

/**
 * read_kind_is_asked - Is this kind of object one the caller asked for?
 * @ask: the ask; @kind: S_IFMT of the object; @folder: the folder face.
 * Return: 1 when it may be read.
 */
static int read_kind_is_asked(const WpeReadAsk *ask, mode_t kind, int folder)
{
 if (folder)
  return S_ISDIR(kind);
 if (S_ISREG(kind))
  return (ask->kinds & WPE_READ_KIND_FILE) != 0;
 if (S_ISFIFO(kind))
  return (ask->kinds & WPE_READ_KIND_PIPE) != 0;
 return 0;
}

/**
 * read_bound_refuses - Does the bound refuse an object of this size?
 * @ask: the ask; @st: the stat of a regular file.
 * Return: 1 when the file is over a bound that refuses.
 */
static int read_bound_refuses(const WpeReadAsk *ask, const struct stat *st)
{
 if (ask->bound == WPE_READ_UNBOUNDED || ask->over != WPE_READ_WHOLE_OR_REFUSE)
  return 0;
 if (!S_ISREG(st->st_mode) || st->st_size < 0)
  return 0;
 return (unsigned long long)st->st_size > (unsigned long long)ask->bound;
}

/**
 * read_access_mode - The access mode a system reports for a descriptor.
 * @fd: the descriptor; @is_pipe: it is one end of a pipe.
 *
 * The one place the owner reads the mode of a pipe end, for the probe and for
 * the judgement of a start descriptor alike.  The seam read-pipe-ends-untold
 * makes every pipe end say O_RDWR, as FreeBSD and OpenBSD do, so a Linux run
 * plays them.  A test hook only.
 * Return: O_RDONLY, O_WRONLY or O_RDWR, or -1 with errno set.
 */
static int read_access_mode(int fd, int is_pipe)
{
 int flags = fcntl(fd, F_GETFL);

 if (flags < 0)
  return -1;
 if (is_pipe && wpe_test_fault_count(WPE_TEST_FAULT_READ_PIPE_ENDS_UNTOLD) != 0)
  return O_RDWR;
 return flags & O_ACCMODE;
}

/**
 * read_probe_pipe - Learn two facts of this system's pipes from one probe.
 *
 * Lets the load tell a pipe that a program made (no name anywhere) from a FIFO
 * on a file system: the first has the device of this probe, the second the
 * file system's own.  It also learns whether this system says which end of a
 * pipe is the writing one (Linux and NetBSD do; FreeBSD and OpenBSD report
 * both ends as two-way), so `xwpe /dev/fd/1 | cat` keeps its output
 * everywhere.  The probe is made and closed at once.  When it cannot be made
 * the ends are taken as untold, the safe side: no output can be lost.
 * The seam read-probe-pipe-fails makes the probe fail, so a test plays a
 * system that has run out of descriptors.  A test hook only.
 */
static void read_probe_pipe(void)
{
 int ends[2];
 struct stat st;

 read_probe_known = 0;
 read_ends_told = 0;
 if (wpe_test_fault_count(WPE_TEST_FAULT_READ_PROBE_PIPE_FAILS) != 0)
  return;
 if (pipe(ends) != 0)
  return;
 if (fstat(ends[0], &st) == 0)
 {
  wpe_seen_ident_of_device(&st, &read_probe_ident);
  read_probe_known = 1;
 }
 read_ends_told = read_access_mode(ends[1], 1) == O_WRONLY;
 close(ends[0]);
 close(ends[1]);
}

/**
 * read_pipe_ends_told - Does this system say which end of a pipe writes?
 * Return: 1 when the access mode of a pipe's writing end is O_WRONLY.
 */
static int read_pipe_ends_told(void)
{
 if (!read_probe_known)
  read_probe_pipe();
 return read_ends_told;
}

/**
 * read_forget_own_fifos - Drop the table of FIFOs the editor made.
 */
static void read_forget_own_fifos(void)
{
 size_t i;

 for (i = 0; i < read_own_count; i++)
  free(read_own_fifos[i]);
 free(read_own_fifos);
 read_own_fifos = NULL;
 read_own_count = 0;
}

/**
 * read_pipe_is_unnamed - Is this FIFO one that a program made with no name?
 * @st: the stat of the object held.
 * Return: 1 for an unnamed pipe, and also when this system's pipe device is not known.
 */
static int read_pipe_is_unnamed(const struct stat *st)
{
 if (!read_probe_known)
  read_probe_pipe();
 if (!read_probe_known)
  return 1;
 return wpe_seen_ident_on_device(st, &read_probe_ident);
}

/**
 * read_pipe_is_own - Is this FIFO one the editor made by name?
 * @st: the stat of the object held.
 *
 * Each noted path is asked what it leads to now, because the debugger makes
 * its FIFOs again at every start: the table is keyed by path and the
 * comparison is with what that path leads to at this moment.
 * Return: 1 when the object is one of them.
 */
static int read_pipe_is_own(const struct stat *st)
{
 struct stat own;
 size_t i;

 for (i = 0; i < read_own_count; i++)
 {
  if (stat(read_own_fifos[i], &own) != 0 || !S_ISFIFO(own.st_mode))
   continue;
  if (wpe_seen_same_now(&own, st))
   return 1;
 }
 return 0;
}

/**
 * read_named_pipe_ok - May a FIFO met by a name be read?
 * @st: the stat of the name or of the descriptor held.
 *
 * Lets a user open a FIFO that has a name on a file system and keeps a
 * pipe the editor made itself (a server's, the debugger's) out of reach of a
 * name that leads to it, such as a link to /proc/self/fd/N.
 * Return: 1 when it may.
 */
static int read_named_pipe_ok(const struct stat *st)
{
 if (read_pipe_is_unnamed(st))
  return 0;
 return !read_pipe_is_own(st);
}

/**
 * read_judge_stat - Decide from a stat whether the object may be read.
 * @ask: the ask; @st: the stat of the name or of the descriptor; @tty: the
 * descriptor is a terminal (0 for a look by name); @folder: the folder face;
 * @o: the outcome.
 * Return: 0 to go on, -1 with the outcome set.
 */
static int read_judge_stat(const WpeReadAsk *ask, const struct stat *st, int tty,
                           int folder, WpeReadOutcome *o)
{
 if (S_ISLNK(st->st_mode))
 {
  o->why = WPE_READ_IS_A_LINK;
  return -1;
 }
 if (!read_kind_is_asked(ask, st->st_mode, folder))
 {
  read_note_not_a_file(o, st->st_mode, tty, folder);
  return -1;
 }
 if (S_ISFIFO(st->st_mode) && !read_named_pipe_ok(st))
 {
  read_note_not_a_file(o, st->st_mode, tty, folder);
  return -1;
 }
 read_note_stat(o, st);
 if (!folder && read_bound_refuses(ask, st))
 {
  o->why = WPE_READ_TOO_LARGE;
  o->bound = ask->bound;
  return -1;
 }
 return 0;
}

/**
 * read_look_before - Look at the name before anything is opened.
 * @path: the name; @ask: the ask; @folder: the folder face; @o: the outcome.
 *
 * A pipe, a socket, a device and a terminal are told from this look and are
 * never opened, so nothing waits and no device sees an open.
 * Return: 0, or -1 with the outcome set.
 */
static int read_look_before(const char *path, const WpeReadAsk *ask, int folder,
                            WpeReadOutcome *o)
{
 struct stat st;
 int flags = ask->how == WPE_READ_NAMED_NOFOLLOW ? AT_SYMLINK_NOFOLLOW : 0;

 if (fstatat(ask->dirfd, path, &st, flags) != 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 return read_judge_stat(ask, &st, 0, folder, o);
}

/**
 * read_target_open_fd - The one open of a file or a folder by name.
 * @path: the name; @ask: the ask; @folder: the folder face.
 *
 * Without waiting for a writer or a carrier, without becoming the
 * controlling terminal, closed on exec; not following a link at the name when
 * the ask says so.
 * Return: the descriptor, or -1 with errno set.
 */
static int read_target_open_fd(const char *path, const WpeReadAsk *ask, int folder)
{
 int flags = READ_FLAGS_BASE;

 if (ask->how == WPE_READ_NAMED_NOFOLLOW)
  flags |= O_NOFOLLOW;
 if (folder)
  flags |= O_DIRECTORY;
 return openat(ask->dirfd, path, flags);
}

/**
 * read_open_failure - Say why an open failed.
 * @path: the name; @ask: the ask; @err: the errno of the open; @o: the outcome.
 *
 * Another file at the name is decided from the name, never from the errno,
 * because each system has its own word for a link met by an open: when links
 * are not followed the name is looked at again and a link is named as one.
 */
static void read_open_failure(const char *path, const WpeReadAsk *ask, int err,
                              WpeReadOutcome *o)
{
 struct stat st;

 if (ask->how == WPE_READ_NAMED_NOFOLLOW &&
     fstatat(ask->dirfd, path, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))
 {
  o->why = WPE_READ_IS_A_LINK;
  return;
 }
 read_note_system(o, err);
}

/**
 * read_target_expected - Is the object held the one the caller looked at?
 * @ask: the ask; @o: the outcome, whose seen is the object held.
 * Return: 0 when nothing was expected or it is the same, -1 with the outcome set.
 */
static int read_target_expected(const WpeReadAsk *ask, WpeReadOutcome *o)
{
 WpeSeenIs is;

 if (ask->expect == NULL)
  return 0;
 is = wpe_seen_judge(ask->expect, &o->seen);
 if (is == WPE_SEEN_SAME)
  return 0;
 o->why = WPE_READ_OTHER_FILE;
 o->unsure = is == WPE_SEEN_UNSURE;
 return -1;
}

/**
 * read_target_hold - Judge the object a descriptor holds, before a byte is read.
 * @fd: the descriptor; @ask: the ask; @folder: the folder face; @o: the outcome.
 * Return: 0, or -1 with the outcome set; the descriptor is not closed here.
 */
static int read_target_hold(int fd, const WpeReadAsk *ask, int folder, WpeReadOutcome *o)
{
 struct stat st;
 int tty;

 if (fstat(fd, &st) != 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 tty = S_ISCHR(st.st_mode) && isatty(fd);
 if (read_judge_stat(ask, &st, tty, folder, o) != 0)
  return -1;
 if (wpe_seen_look_fd(fd, &o->seen) != 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 return read_target_expected(ask, o);
}

/**
 * read_clear_nonblock - Back to blocking reads on a regular file.
 * @fd: the descriptor; @ask: the ask; @o: the outcome (what was found).
 *
 * A pipe asked for by kind stays non-blocking: its reader waits in an event
 * loop, not in read.
 */
static void read_clear_nonblock(int fd, const WpeReadAsk *ask, const WpeReadOutcome *o)
{
 int fl;

 if (S_ISFIFO(o->mode) && (ask->kinds & WPE_READ_KIND_PIPE))
  return;
 fl = fcntl(fd, F_GETFL);
 if (fl >= 0)
  (void)fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
}

static int read_name_refused_silent(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o);

/**
 * read_begin - Open, judge and release a name for reading.
 * @path: the name; @ask: the ask; @folder: the folder face; @o: the outcome.
 * Return: the descriptor, or -1 with the outcome set.
 */
static int read_begin(const char *path, const WpeReadAsk *ask, int folder, WpeReadOutcome *o)
{
 int fd;

 memset(o, 0, sizeof *o);
 o->why = WPE_READ_DONE;
 if (read_name_refused_silent(path, ask, o) || read_look_before(path, ask, folder, o) != 0)
  return -1;
 fd = read_target_open_fd(path, ask, folder);
 if (fd < 0)
 {
  read_open_failure(path, ask, errno, o);
  return -1;
 }
 if (read_target_hold(fd, ask, folder, o) != 0)
 {
  close(fd);
  return -1;
 }
 if (!folder)
  read_clear_nonblock(fd, ask, o);
 return fd;
}

/**
 * wpe_read_open - Open a file for a reader that has its own loop.
 * @path: the name; @ask: what the caller asks for; @o: the outcome.
 *
 * Lets a copy, a load or a search read a file the user or a folder named
 * without ever waiting on a pipe or taking the user's keys from a terminal.
 * Return: the descriptor, judged and no longer non-blocking, or -1.
 */
int wpe_read_open(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 return read_begin(path, ask, 0, o);
}

/**
 * read_folder_enter - Open the folder named @comp below an open folder, never through a link.
 * @fd: the open folder; @comp: one part of a path; @as: how it is opened.
 *
 * Each system has its own word for a link met by an open, so the name is
 * looked at and the errno of the open is not read.
 * Return: the descriptor, or -1 with errno set, ELOOP for a link.
 */
static int read_folder_enter(int fd, const char *comp, int as)
{
 int next = openat(fd, comp, as | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), err = errno;
 struct stat st;

 if (next >= 0)
  return next;
 if (fstatat(fd, comp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))
  err = ELOOP;
 errno = err;
 return -1;
}

/**
 * wpe_read_folder_below - Go down from an open folder, one part at a time, never through a link.
 * @rootfd: the folder to begin in; @rel_dir/@len: the folders below it, none
 * for @rootfd itself; @as: how each is opened: O_RDONLY, or
 * WPE_PLATFORM_FOLDER_WAY for one that is only a way.
 * Return: the descriptor of the last one, or -1 with errno set: ELOOP for a
 * link, ENOTDIR for what is no folder, ENOENT for one that is not there.
 */
int wpe_read_folder_below(int rootfd, const char *rel_dir, size_t len, int as)
{
 char comp[WPE_PATH_SIZE];
 const char *p = rel_dir, *stop = rel_dir + len, *end;
 int fd = fcntl(rootfd, F_DUPFD_CLOEXEC, 0), next, err;

 while (fd >= 0 && p < stop)
 {
  end = memchr(p, '/', (size_t)(stop - p));
  if (end == NULL)
   end = stop;
  if (end == p || (size_t)(end - p) >= sizeof comp)
  {
   close(fd);
   errno = EINVAL;
   return -1;
  }
  memcpy(comp, p, (size_t)(end - p));
  comp[end - p] = '\0';
  next = read_folder_enter(fd, comp, as);
  err = errno;
  close(fd);
  errno = err;
  fd = next;
  p = end < stop ? end + 1 : end;
 }
 return fd;
}

/**
 * wpe_read_place_folder - Open the folder of a place that was resolved and judged, following no link.
 * @real: the place, absolute, with no link left in it; @leaf: receives its
 * name in the folder, a part of @real.
 *
 * A program that puts a link in place of a folder after the editor judged a
 * file cannot lead the editor to another one: a resolved place has no link in
 * it, so a link met here was put there since.  The user's own links were
 * followed when the place was resolved and go on working.  Where the system
 * opens a folder as a way only, one that cannot be read is still gone through.
 * Return: the descriptor, for names in the folder only, or -1 with errno set:
 * ELOOP when a folder on the way is a link now.
 */
int wpe_read_place_folder(const char *real, const char **leaf)
{
 const char *slash = strrchr(real, '/');
 int root, fd, err;

 if (real[0] != '/' || slash[1] == '\0')
 {
  errno = EINVAL;
  return -1;
 }
 *leaf = slash + 1;
 root = open("/", WPE_PLATFORM_FOLDER_WAY | O_DIRECTORY | O_CLOEXEC);
 if (root < 0 || slash == real)
  return root;
 fd = wpe_read_folder_below(root, real + 1, (size_t)(slash - real) - 1, WPE_PLATFORM_FOLDER_WAY);
 err = errno;
 close(root);
 errno = err;
 return fd;
}

/**
 * wpe_read_name_ok - Judge a name without opening it.
 * @path: the name; @ask: what the caller asks for; @o: the outcome.
 *
 * Lets a caller refuse before it changes anything: a project about to
 * replace the open one is checked first, so a pipe or an oversized file
 * leaves the open project as it was.
 * Return: 0 when the name leads to a file that may be read, else -1.
 */
int wpe_read_name_ok(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 memset(o, 0, sizeof *o);
 o->why = WPE_READ_DONE;
 if (read_name_refused_silent(path, ask, o))
  return -1;
 return read_look_before(path, ask, 0, o);
}

/**
 * read_buffer_grow - Double the buffer a read is filling.
 * @buf: the buffer; @cap: its size, doubled on success; @o: the outcome.
 *
 * Lets a large file be read whole without the caller guessing its size
 * (a file under /proc says 0).  When memory runs out the user gets the
 * usual out-of-memory answer, never a half-read file.
 * Return: the grown buffer, or NULL after freeing @buf with the outcome set.
 */
static char *read_buffer_grow(char *buf, size_t *cap, WpeReadOutcome *o)
{
 size_t want = *cap * 2;
 char *grown = realloc(buf, want);

 if (grown == NULL)
 {
  free(buf);
  o->why = WPE_READ_NO_MEMORY;
  return NULL;
 }
 *cap = want;
 return grown;
}

/**
 * read_all_bounded - Read a descriptor to its end, never past the bound.
 * @fd: the descriptor; @ask: the ask; @len: receives the byte count; @o: the outcome.
 *
 * The count is of the bytes really read: a file under /proc or /sys reports
 * a size of 0 and gives more, so the size is only an early refusal.  One
 * byte over the bound is TOO_LARGE, or the cut when the ask says cut.
 * Return: the bytes (NUL-ended, malloc'd), or NULL with the outcome set.
 */
static char *read_all_bounded(int fd, const WpeReadAsk *ask, size_t *len, WpeReadOutcome *o)
{
 size_t cap = READ_CHUNK, used = 0, want;
 char *buf = malloc(cap);
 ssize_t got;

 if (buf == NULL)
 {
  o->why = WPE_READ_NO_MEMORY;
  return NULL;
 }
 for (;;)
 {
  if (ask->bound != WPE_READ_UNBOUNDED && used > ask->bound)
   break;
  if (used + READ_CHUNK + 1 > cap)
  {
   buf = read_buffer_grow(buf, &cap, o);
   if (buf == NULL)
    return NULL;
  }
  want = cap - used - 1;
  if (ask->bound != WPE_READ_UNBOUNDED && want > ask->bound + 1 - used)
   want = ask->bound + 1 - used;
  got = read(fd, buf + used, want);
  if (got < 0 && errno == EINTR)
   continue;
  if (got < 0)
  {
   read_note_system(o, errno);
   free(buf);
   return NULL;
  }
  if (got == 0)
   break;
  used += (size_t)got;
 }
 if (ask->bound != WPE_READ_UNBOUNDED && used > ask->bound)
 {
  if (ask->over == WPE_READ_WHOLE_OR_REFUSE)
  {
   o->why = WPE_READ_TOO_LARGE;
   o->bound = ask->bound;
   free(buf);
   return NULL;
  }
  used = ask->bound;
  o->cut = 1;
  o->bound = ask->bound;
 }
 buf[used] = '\0';
 *len = used;
 return buf;
}

/**
 * wpe_read_text - Read a whole file into memory.
 * @path: the name; @ask: what the caller asks for; @len: receives the byte
 * count (the bytes may hold NUL); @o: the outcome.
 *
 * Lets a caller that writes the file back (options, a project, a before
 * image) hold it whole or not at all: a file over the bound is refused with
 * the bound named, never cut short and saved short.
 * Return: the bytes, NUL-ended, to be freed; NULL with the outcome set.
 */
char *wpe_read_text(const char *path, const WpeReadAsk *ask, size_t *len, WpeReadOutcome *o)
{
 char *text;
 int fd = read_begin(path, ask, 0, o);

 if (fd < 0)
  return NULL;
 text = read_all_bounded(fd, ask, len, o);
 close(fd);
 return text;
}

/**
 * wpe_read_text_fd - Read a whole file the caller has open into memory.
 * @fd: a regular file, judged by the caller and at its start; it stays open.
 * @ask: its bound; @len: receives the byte count; @o: the outcome.
 *
 * Lets a writer keep the old bytes of the very file it is about to write,
 * whatever has the file's name by then.
 * Return: the bytes, NUL-ended, to be freed; NULL with the outcome set.
 */
char *wpe_read_text_fd(int fd, const WpeReadAsk *ask, size_t *len, WpeReadOutcome *o)
{
 memset(o, 0, sizeof *o);
 o->why = WPE_READ_DONE;
 return read_all_bounded(fd, ask, len, o);
}

/**
 * ReadStreamHold - The bytes a memory stream gives a reader, and where it is.
 * @bytes: the copy the stream owns, freed when the caller closes the stream.
 * @len: how many bytes a reader may get.
 * @at: where the next read starts.
 */
typedef struct {
 char *bytes;
 size_t len;
 size_t at;
} ReadStreamHold;

/**
 * read_stream_release - Free a hold's bytes, and the hold itself.
 * @hold: the bytes the stream was given.
 *
 * Both callback families take this as the close of the stream, so fclose frees
 * the bytes and no caller keeps a second pointer to release.  The temporary
 * file a system with neither family falls back to calls it itself, once the
 * file holds the bytes.
 * Return: 0, the answer both families of a memory stream take.
 */
static int read_stream_release(void *hold)
{
 ReadStreamHold *h = hold;

 free(h->bytes);
 free(h);
 return 0;
}

/* A callback family reads and seeks through functions of its own; a temporary
   file needs neither, so the helpers both families share live under them. */
#if WPE_PLATFORM_MEMORY_STREAM != WPE_PLATFORM_MEMORY_STREAM_NONE

/**
 * read_stream_slice - How many bytes a read of this much gives from where the stream is.
 * @h: the stream's own bytes; @want: what the reader asked for.
 * Return: the bytes to give, 0 at the end of them.
 */
static size_t read_stream_slice(const ReadStreamHold *h, size_t want)
{
 if (h->at >= h->len)
  return 0;
 if (want > h->len - h->at)
  return h->len - h->at;
 return want;
}

/**
 * read_stream_take - Give a reader the bytes at the stream's place and move past them.
 * @hold: the stream's own bytes; @buf/@want: the reader's buffer and how many
 * bytes it asked for.
 *
 * A want larger than what is left gives what is left, so a reader is never
 * given a byte the file does not hold.  The funopen family counts in an int and
 * its wrapper refuses a negative count before it reaches here, so what comes in
 * is always a count the reader asked for.
 * Return: the bytes given, 0 at the end of them (which sets the stream's end).
 */
static ssize_t read_stream_take(ReadStreamHold *hold, char *buf, size_t want)
{
 size_t take = read_stream_slice(hold, want);

 memcpy(buf, hold->bytes + hold->at, take);
 hold->at += take;
 return (ssize_t)take;
}

/**
 * read_stream_move_to - Land a seek of the stream, and say where it landed.
 * @hold: the stream's own bytes; @by: the place asked for; @whence: what it
 * counts from.
 *
 * What the user gets: a place inside the file's own bytes, so ftell never
 * reports a stream longer than the file it came from.  A seek past the end is
 * refused, where a file would allow it and leave the gap to read as the end of
 * the file: this stream's length is the file's, and a place past it is a place
 * no byte of the file answers to.
 * Return: the place, or -1 with errno set.
 */
static long long read_stream_move_to(ReadStreamHold *hold, long long by, int whence)
{
 long long at = (long long)hold->at;

 if (whence == SEEK_SET)
  at = by;
 else if (whence == SEEK_CUR)
  at += by;
 else if (whence == SEEK_END)
  at = (long long)hold->len + by;
 else
 {
  errno = EINVAL;
  return -1;
 }
 if (at < 0 || (unsigned long long)at > (unsigned long long)hold->len)
 {
  errno = EINVAL;
  return -1;
 }
 hold->at = (size_t)at;
 return at;
}

#endif

/* The three constructions of the stream, one per system, each named
   read_stream_of_hold: the two callback families differ only in the shape the
   library asks for, and the third holds the bytes in a temporary file.  All
   three leave the hold to the caller when they fail and take it when they
   succeed, and each says in @o the cause it alone knows. */
#if WPE_PLATFORM_MEMORY_STREAM == WPE_PLATFORM_MEMORY_STREAM_COOKIE

/**
 * read_stream_cookie_read - The read the cookie family calls.
 * @hold: the stream's own bytes; @buf/@want: the reader's buffer and how many
 * bytes it asked for.
 *
 * What the user gets: the file's own bytes from where the reader is, and then
 * the end of the stream, so a line loop stops where the file does and a reader
 * that counts is given the count the file has.
 * Return: the bytes given, 0 at the end of them.
 */
static ssize_t read_stream_cookie_read(void *hold, char *buf, size_t want)
{
 return read_stream_take(hold, buf, want);
}

/**
 * read_stream_cookie_seek - The seek the cookie family calls.
 * @hold: the stream's own bytes; @pos: the place asked for, which this lands;
 * @whence: what the place counts from.
 *
 * What the user gets: an fseek that lands inside the file's own bytes and an
 * ftell that never reports a longer file.  The place is the type this library's
 * own prototype asks for, which is glibc's wider one and off_t elsewhere.
 * Return: 0 when the place landed, -1 with errno set when it did not.
 */
static int read_stream_cookie_seek(void *hold, WpePlatformStreamOffset *pos, int whence)
{
 long long at = read_stream_move_to(hold, (long long)*pos, whence);

 if (at < 0)
  return -1;
 *pos = (WpePlatformStreamOffset)at;
 return 0;
}

/**
 * read_stream_of_hold - A stream of the cookie family over bytes it owns.
 * @hold: the bytes, which the stream frees when the caller closes it;
 * @o: the outcome, which says why no stream could be had.
 *
 * What the user gets: a stream over the bytes the read owner took from the
 * file, which the caller reads and closes and does nothing else for.
 * Return: the stream, or NULL when the library could not make one.
 */
static FILE *read_stream_of_hold(ReadStreamHold *hold, WpeReadOutcome *o)
{
 cookie_io_functions_t calls;
 FILE *fp;

 calls.read = read_stream_cookie_read;
 calls.write = NULL;
 calls.seek = read_stream_cookie_seek;
 calls.close = read_stream_release;
 fp = fopencookie(hold, "r", calls);
 if (fp == NULL)
  o->why = WPE_READ_NO_MEMORY;   /* the one thing that stops this call */
 return fp;
}

#elif WPE_PLATFORM_MEMORY_STREAM == WPE_PLATFORM_MEMORY_STREAM_FUNOPEN

/**
 * read_stream_fun_read - The read the funopen family calls.
 * @hold: the stream's own bytes; @buf/@want: the reader's buffer and how many
 * bytes it asked for, in the int this family counts in.
 *
 * What the user gets: the file's own bytes from where the reader is, and then
 * the end of the stream.  A count the family cannot hold, an int that is
 * negative, is answered as an error instead of read as a size, so no reader is
 * given bytes from anywhere but the file.
 * Return: the bytes given, 0 at the end of them, -1 with errno set on a count
 * that is not one.
 */
static int read_stream_fun_read(void *hold, char *buf, int want)
{
 if (want < 0)
 {
  errno = EINVAL;
  return -1;
 }
 return (int)read_stream_take(hold, buf, (size_t)want);
}

/**
 * read_stream_fun_seek - The seek the funopen family calls.
 * @hold: the stream's own bytes; @pos: the place asked for; @whence: what it
 * counts from.
 *
 * What the user gets: an fseek that lands inside the file's own bytes and an
 * ftell that never reports a longer file.
 * Return: the place it landed, or -1 with errno set when it did not.
 */
static off_t read_stream_fun_seek(void *hold, off_t pos, int whence)
{
 return (off_t)read_stream_move_to(hold, (long long)pos, whence);
}

/**
 * read_stream_of_hold - A stream of the funopen family over bytes it owns.
 * @hold: the bytes, which the stream frees when the caller closes it;
 * @o: the outcome, which says why no stream could be had.
 *
 * What the user gets: a stream over the bytes the read owner took from the
 * file, which the caller reads and closes and does nothing else for.
 * Return: the stream, or NULL when the library could not make one.
 */
static FILE *read_stream_of_hold(ReadStreamHold *hold, WpeReadOutcome *o)
{
 FILE *fp = funopen(hold, read_stream_fun_read, NULL, read_stream_fun_seek,
                    read_stream_release);

 if (fp == NULL)
  o->why = WPE_READ_NO_MEMORY;   /* the one thing that stops this call */
 return fp;
}

#else

/**
 * read_stream_of_hold - A stream over a temporary file, where no family exists.
 * @hold: the bytes, which the file takes a copy of and this then frees;
 * @o: the outcome, which says why no stream could be had.
 *
 * What the user gets: the same stream the two families give, on a system that
 * has neither (illumos, AIX).  A reader is given the file's own bytes and then
 * the end of the stream, and fclose is the whole of the cleanup.  What it costs
 * is a file in the temp folder for as long as the stream is open, a descriptor
 * of its own, and a stream a caller could write to, where neither family gives
 * one: the callers of this face read, and a write would change only the copy.
 * Return: the stream, or NULL when no temporary file could be had or filled.
 */
static FILE *read_stream_of_hold(ReadStreamHold *hold, WpeReadOutcome *o)
{
 size_t len = hold->len;
 size_t put;
 FILE *fp = tmpfile();

 if (fp == NULL)
 {
  read_note_system(o, errno);   /* a full descriptor table, a temp folder that refuses */
  return NULL;
 }
 put = len == 0 ? 0 : fwrite(hold->bytes, 1, len, fp);
 if (put != len)
 {
  read_note_system(o, errno);   /* the temp folder ran out of room, or the file failed */
  fclose(fp);
  return NULL;
 }
 rewind(fp);
 read_stream_release(hold);   /* the file holds the bytes now */
 return fp;
}

#endif

/**
 * read_stream_of_bytes - A stream over bytes the stream then owns.
 * @bytes/@len: the bytes (malloc'd) and how many of them a reader may get;
 * @o: the outcome, which says why no stream could be had.
 *
 * What the user gets: a reader of a file under a bound reads that file's bytes
 * and then the end of the stream, so a line loop stops where the file does and
 * a reader that counts is given the count the file has, on every system.  The
 * stream owns the bytes and fclose frees them, so no caller keeps a second
 * pointer to release.  A library's own memory stream does neither on every
 * system: with a buffer of the caller's it leaks when the caller only closes
 * the stream, and with none of its own it hands a reader a byte the file does
 * not hold wherever its read runs to the end of the buffer it was given.  An
 * empty text is a stream already at its end.
 * Return: the stream, or NULL with the outcome set (the bytes are freed).
 */
static FILE *read_stream_of_bytes(char *bytes, size_t len, WpeReadOutcome *o)
{
 ReadStreamHold *hold = malloc(sizeof *hold);
 FILE *fp;

 if (hold == NULL)
 {
  free(bytes);
  o->why = WPE_READ_NO_MEMORY;
  return NULL;
 }
 hold->bytes = bytes;
 hold->len = len;
 hold->at = 0;
 fp = read_stream_of_hold(hold, o);
 if (fp == NULL)
  read_stream_release(hold);
 return fp;
}

/**
 * read_stream_of_descriptor - A stream on a judged descriptor.
 * @fd: the descriptor; @o: the outcome.
 * Return: the stream (fclose closes the descriptor), or NULL.
 */
static FILE *read_stream_of_descriptor(int fd, WpeReadOutcome *o)
{
 FILE *fp = fdopen(fd, "r");

 if (fp == NULL)
 {
  o->why = WPE_READ_NO_MEMORY;
  close(fd);
 }
 return fp;
}

/**
 * wpe_read_stream_open - Open a file for a reader that takes a line at a time.
 * @path: the name; @ask: what the caller asks for; @o: the outcome.
 *
 * Lets the header check, the include search, the option and project readers
 * keep their fgets and getline loops over a name a user or a folder chose.
 * A bound that refuses gives a stream over the bytes read whole, so the
 * reader never sees more than the bound; no bound gives a stream on the
 * descriptor, which ends when the regular file does.  Close it with fclose.
 * Return: the stream, or NULL with the outcome set.
 */
FILE *wpe_read_stream_open(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 char *text;
 size_t len;
 int fd = read_begin(path, ask, 0, o);

 if (fd < 0)
  return NULL;
 if (ask->bound == WPE_READ_UNBOUNDED)
  return read_stream_of_descriptor(fd, o);
 text = read_all_bounded(fd, ask, &len, o);
 close(fd);
 if (text == NULL)
  return NULL;
 return read_stream_of_bytes(text, len, o);   /* the stream owns the bytes now */
}

/** What tells whether a folder answers (wpe_read_set_far_hook). */
static int (*read_folder_answers)(const char *folder, int ms);
static int (*read_folder_answers_asked)(const char *folder, int ms);

void wpe_read_set_far_hook(int (*answers)(const char *folder, int ms),
                           int (*answers_asked)(const char *folder, int ms))
{
 read_folder_answers = answers;
 read_folder_answers_asked = answers_asked;
}

/* How hard a mount is asked. */
typedef enum {
 READ_LATELY,        /* the answer of a second ago is good enough */
 READ_AGAIN,         /* one remembered as silent is asked again */
 READ_ASKED          /* every mount is asked now, for what the user pressed a key for: it may
                        have died in the second since it last answered */
} read_asking_t;

int wpe_read_mount_silent(const char *path)
{
 return(read_folder_answers != NULL && wpe_seen_is_mount_point(AT_FDCWD, path) &&
        !wpe_seen_mount_is_local(path) && !(*read_folder_answers)(path, WPE_FAR_ANSWER_MS));
}

#define READ_MOUNTS_KEPT 32       /* mount points whose last answer is remembered */
#define READ_LINKS_MAX   40        /* links followed in one path, as the kernel does */

/** read_mount_silent_lately - wpe_read_mount_silent, asked once a second for one mount.
 *
 * @path: the name; @asking: how hard.
 * Many folders of one look lie on the same few mounts: a child is not sent to
 * the mount for each of them.
 */
static int read_mount_silent_lately(const char *path, read_asking_t asking)
{
 static struct { char path[WPE_PATH_SIZE]; time_t when; int silent; } kept[READ_MOUNTS_KEPT];
 static int next;
 int (*answers)(const char *folder, int ms) = asking == READ_ASKED ? read_folder_answers_asked : read_folder_answers;
 struct timespec now;
 int i;

 if (read_folder_answers == NULL || !wpe_seen_is_mount_point(AT_FDCWD, path))
  return(0);
 (void)clock_gettime(CLOCK_MONOTONIC, &now);
 for (i = 0; i < READ_MOUNTS_KEPT && strcmp(kept[i].path, path); i++)
  ;
 if (i < READ_MOUNTS_KEPT && now.tv_sec - kept[i].when <= 1 && asking != READ_ASKED &&
     !(asking == READ_AGAIN && kept[i].silent))
  return(kept[i].silent);
 if (i == READ_MOUNTS_KEPT)
 {
  i = next;
  next = (next + 1) % READ_MOUNTS_KEPT;
 }
 kept[i].silent = !wpe_seen_mount_is_local(path) && !(*answers)(path, WPE_FAR_ANSWER_MS);
 (void)clock_gettime(CLOCK_MONOTONIC, &now);         /* a silent mount took its time */
 kept[i].when = now.tv_sec;
 if (wpe_path_copy(kept[i].path, sizeof kept[i].path, path))
  kept[i].path[0] = '\0';
 return(kept[i].silent);
}

/** read_link_target - Where the link @name of the folder @dirfd leads, into @target.
 *
 * Return: 1, 0 when @name is no link, -1 when nothing can be found behind it.
 */
static int read_link_target(int dirfd, const char *name, char target[WPE_PATH_SIZE])
{
 ssize_t len = readlinkat(dirfd, name, target, WPE_PATH_SIZE - 1);

 if (len < 0)
  return(errno == EINVAL ? 0 : -1);
 target[len] = '\0';
 return(1);
}

/** read_way_link - Put what the link @way leads to before @rest.
 *
 * Return: 1 when @way is a link (it is cut back to where its target begins),
 * 0 when it is none, -1 when nothing can be found behind it.
 */
static int read_way_link(char way[WPE_PATH_SIZE], char rest[WPE_PATH_SIZE])
{
 char target[WPE_PATH_SIZE], more[WPE_PATH_SIZE];
 int link = read_link_target(AT_FDCWD, way, target);
 char *slash;

 if (link <= 0)
  return(link);
 if (wpe_path_join(more, sizeof more, target, rest) || wpe_path_copy(rest, WPE_PATH_SIZE, more))
  return(-1);
 slash = strrchr(way, '/');
 if (target[0] == '/')
  way[0] = '\0';
 else if (slash)
  slash[1] = '\0';
 else
  way[0] = '\0';
 return(1);
}

/** The folder the last whole look went through to its end: no link and no silent
 * mount on the way.  A project's folders are listed one after the other, and
 * those beside each other share the folder above. */
static struct {
 char path[WPE_PATH_SIZE];          /* "": none */
 struct timespec when;              /* when the look at its first part began */
} read_above;

/** read_above_covers - Was the folder above @path found good in this very second?
 *
 * Return: the length of its name in @path, 0 when @path is to be looked at whole.
 */
static size_t read_above_covers(const char *path, const struct timespec *now)
{
 size_t len = strlen(read_above.path);

 if (len == 0 || now->tv_sec != read_above.when.tv_sec)
  return(0);
 return(strncmp(path, read_above.path, len) == 0 && path[len] == '/' ? len : 0);
}

/** read_above_note - Remember the first @len bytes of @way as a folder found good at @when. */
static void read_above_note(char way[WPE_PATH_SIZE], size_t len, const struct timespec *when)
{
 while (len > 0 && way[len - 1] == '/')
  len--;
 way[len] = '\0';
 if (wpe_path_copy(read_above.path, sizeof read_above.path, way))
  read_above.path[0] = '\0';
 read_above.when = *when;
}

/** read_whole_name - @path from the root, into @whole when it is relative.
 *
 * What the user gets: a name typed in a working folder that lies deep in a dead
 * mount is known to be on it.
 * Return: the name; @path itself when nobody knows the working folder.
 */
static const char *read_whole_name(const char *path, char whole[WPE_PATH_SIZE])
{
 char here[WPE_PATH_SIZE];

 if (path[0] == '/' || getcwd(here, sizeof here) == NULL || here[0] != '/' ||
     wpe_path_join(whole, WPE_PATH_SIZE, here, path))
  return(path);
 return(whole);
}

/** read_path_silent - wpe_read_path_silent; @asking: how hard a mount on the way is asked. */
static int read_path_silent(const char *path, read_asking_t asking)
{
 char way[WPE_PATH_SIZE] = "", rest[WPE_PATH_SIZE], name[WPE_PATH_SIZE], whole[WPE_PATH_SIZE];
 struct timespec since;
 int links = 0, link;
 size_t skip, len, above;

 if (read_folder_answers == NULL)
  return(0);
 path = read_whole_name(path, whole);
 (void)clock_gettime(CLOCK_MONOTONIC, &since);
 above = asking == READ_ASKED ? 0 : read_above_covers(path, &since);
 if (above > 0)
  since = read_above.when;
 if (wpe_path_copy(rest, sizeof rest, path + above) ||
     (above > 0 && wpe_path_copy(way, sizeof way, read_above.path)))
  return(0);
 for (;;)
 {
  if (rest[0] == '/' && way[0] == '\0' && wpe_path_copy(way, sizeof way, "/"))
   return(0);
  skip = strspn(rest, "/");
  len = strcspn(rest + skip, "/");
  if (len == 0)
  {
   if (links == 0)
    read_above_note(way, above, &since);
   return(0);
  }
  memcpy(name, rest + skip, len);
  name[len] = '\0';
  memmove(rest, rest + skip + len, strlen(rest + skip + len) + 1);
  if (strcmp(name, ".") == 0)
   continue;                                /* the folder it stands in was asked already */
  above = strlen(way);
  if ((way[0] && way[strlen(way) - 1] != '/' && wpe_path_cat(way, sizeof way, "/")) ||
      wpe_path_cat(way, sizeof way, name))
   return(0);
  if (read_mount_silent_lately(way, asking))
   return(1);
  link = read_way_link(way, rest);
  if (link < 0 || (link && ++links > READ_LINKS_MAX))
   return(0);
 }
}

int wpe_read_path_silent(const char *path)
{
 return(read_path_silent(path, READ_LATELY));
}

int wpe_read_path_silent_asked(const char *path)
{
 return(read_path_silent(path, READ_ASKED));
}

char *wpe_read_real_name(const char *path, char out[WPE_PATH_SIZE])
{
 if (wpe_read_path_silent(path))
 {
  errno = ETIMEDOUT;
  return(NULL);
 }
 return(realpath(path, out));
}

/** The folder whose mounts are looked at, and who is told of those that did not answer. */
typedef struct {
 const char *spelled;               /* as the caller names it */
 char top[WPE_PATH_SIZE];           /* its real name, as the table has it; "" for the root */
 void (*each)(const char *point, void *data);
 void *data;
 int silent;
} read_below_t;

/** read_below_ask - wpe_seen_mounts: ask @point when it lies in the folder.
 *
 * Every mount on the way to it is asked first: one that lies inside a dead one
 * cannot even be looked at. */
static void read_below_ask(const char *point, void *data)
{
 read_below_t *b = data;
 char named[WPE_PATH_SIZE];
 size_t len = strlen(b->top);

 if (strncmp(point, b->top, len) != 0 || point[len] != '/' || point[len + 1] == '\0' ||
     !read_path_silent(point, READ_LATELY))
  return;
 b->silent++;
 if (!wpe_path_join(named, sizeof named, b->spelled, point + len + 1))
  (*b->each)(named, b->data);
}

int wpe_read_mounts_below_silent(const char *top, void (*each)(const char *point, void *data), void *data)
{
 read_below_t b;

 if (wpe_read_real_name(top, b.top) == NULL)
  return(0);
 if (strcmp(b.top, "/") == 0)
  b.top[0] = '\0';
 b.spelled = top;
 b.each = each;
 b.data = data;
 b.silent = 0;
 wpe_seen_mounts(read_below_ask, &b);
 return(b.silent);
}

/** read_link_silent - Does the entry @name of the folder @dirfd lead through a
 * folder that does not answer?  An entry that is no link costs one call. */
static int read_link_silent(int dirfd, const char *name)
{
 char target[WPE_PATH_SIZE], folder[WPE_PATH_SIZE], way[WPE_PATH_SIZE];

 if (read_folder_answers == NULL || read_link_target(dirfd, name, target) != 1)
  return(0);
 if (target[0] == '/')
  return(wpe_read_path_silent(target));
 if (WPE_FMT_WHOLE(way, READ_SPELLING_PROC_FD "%d", dirfd) != WPE_FMT_OK ||
     read_link_target(AT_FDCWD, way, folder) != 1)       /* no /proc: the link is looked at as before */
  return(0);
 return(!wpe_path_join(way, sizeof way, folder, target) && wpe_read_path_silent(way));
}

/** Folders and links left alone since the start because nobody answered there. */
static unsigned long read_silent_met;

unsigned long wpe_read_silent_met(void)
{
 return(read_silent_met);
}

int wpe_read_file_silent(const char *path)
{
 char target[WPE_PATH_SIZE];

 if (read_folder_answers == NULL ||
     (read_link_target(AT_FDCWD, path, target) != 1 && !wpe_seen_is_mount_point(AT_FDCWD, path)) ||
     !wpe_read_path_silent(path))
  return(0);
 read_silent_met++;
 return(1);
}

/** read_name_refused_silent - Refuse, as timed out, a name behind a mount that does not answer.
 * @path, @ask: the name and its ask; @o: the outcome.
 *
 * What the user gets: opening a file or a folder on a dead network mount says
 * so, where the first look at it would sleep in the kernel with every window's
 * text.  A name inside a folder that is open already is not asked for: that
 * folder answered when it was opened.  A mount just found silent is asked
 * again, which is a short question, and never refused from memory: a file of a
 * mount that came back is read, so the assistant has his text to put back.
 * Return: 1 when it was refused, with the outcome set, else 0.
 */
static int read_name_refused_silent(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 if (ask->dirfd != AT_FDCWD || !read_path_silent(path, READ_AGAIN))
  return(0);
 read_silent_met++;
 read_note_system(o, ETIMEDOUT);
 return(1);
}

/**
 * wpe_read_folder - Open a folder to list it.
 * @path: the name; @ask: what the caller asks for; @o: the outcome.
 *
 * The one way to list a folder: opened as a folder and judged on the
 * descriptor, so a name that is a pipe is refused by its kind before it is
 * opened.  A folder on a mount that does not answer, reached through a link or
 * while the mount died under a walk too, is refused as timed out (read_begin).
 * Return: the folder, to be closed with closedir, or NULL with the outcome set.
 */
DIR *wpe_read_folder(const char *path, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 DIR *d;
 int fd = read_begin(path, ask, 1, o);

 if (fd < 0)
  return NULL;
 d = fdopendir(fd);
 if (d == NULL)
 {
  read_note_system(o, errno);
  close(fd);
 }
 return d;
}

/**
 * wpe_read_entry_look - What an entry of an open folder is.
 * @d: the folder; @name: the entry's name; @s: receives the look.
 *
 * Asked of the folder's descriptor and the name, never of a joined path, so a
 * folder swapped for a link in between is not followed.  A link is reported
 * as a link.
 * Return: 0, or -1 with errno set.
 */
int wpe_read_entry_look(DIR *d, const char *name, WpeSeen *s)
{
 return wpe_seen_look_listed(dirfd(d), name, 0, s);
}

/**
 * wpe_read_entry_look_target - What an entry of an open folder leads to.
 * @d: the folder; @name: the entry's name; @s: receives the look.
 *
 * Lets a listing show a link as the file it points to (its size, its date,
 * whether it is a folder), asked of the folder's descriptor and the name like
 * wpe_read_entry_look.  A link whose target is gone has no target: the call
 * fails and the caller asks wpe_read_entry_look for the link itself.  So does
 * a link into a folder that does not answer (ETIMEDOUT): it is listed as the
 * link it is, and the listing does not sleep on it.
 * Return: 0, or -1 with errno set.
 */
int wpe_read_entry_look_target(DIR *d, const char *name, WpeSeen *s)
{
 if (read_link_silent(dirfd(d), name))
 {
  read_silent_met++;
  errno = ETIMEDOUT;
  return -1;
 }
 return wpe_seen_look_listed(dirfd(d), name, 1, s);
}

/**
 * wpe_read_entry_kind - What kind of thing an entry of an open folder is.
 * @d: the folder; @name: the entry's name.
 *
 * Lets a listing offer only what can be read: a folder, a pipe or a socket
 * called t.c is told from a file without opening it.  A link is reported as
 * a link.
 * Return: the S_IFMT bits, 0 when the entry cannot be looked at.
 */
mode_t wpe_read_entry_kind(DIR *d, const char *name)
{
 WpeSeen s;

 if (wpe_read_entry_look(d, name, &s) != 0)
  return 0;
 return wpe_seen_kind(&s);
}

/**
 * wpe_read_outcome_errno - An outcome for a refusal the system gave.
 * @o: the outcome; @err: the errno.
 */
void wpe_read_outcome_errno(WpeReadOutcome *o, int err)
{
 memset(o, 0, sizeof *o);
 read_note_system(o, err);
}

/**
 * wpe_read_outcome_missing - Was the name refused only because it does not exist?
 * @o: the outcome.
 */
int wpe_read_outcome_missing(const WpeReadOutcome *o)
{
 return o->why == WPE_READ_REFUSED_BY_SYSTEM && o->err == ENOENT;
}

/**
 * read_reason_words - The fixed words of a refusal that is not a size.
 * Return: the words, never NULL; "" for no refusal.
 */
static const char *read_reason_words(const WpeReadOutcome *o)
{
 switch (o->why)
 {
 case WPE_READ_DONE:
  return "";
 case WPE_READ_REFUSED_BY_SYSTEM:
  return wpe_path_refused_reason(o->err);
 case WPE_READ_NOT_A_FILE:
  if (o->want_folder)
   return wpe_path_reason_of(WPE_PATH_REASON_NOT_FOLDER);
  return wpe_path_kind_reason(o->kind, o->tty);
 case WPE_READ_IS_A_LINK:
  return wpe_path_reason_of(WPE_PATH_REASON_LINK);
 case WPE_READ_OTHER_FILE:
  return wpe_path_reason_of(o->unsure ? WPE_PATH_REASON_CHANGED : WPE_PATH_REASON_OTHER);
 case WPE_READ_NO_WRITER:
  return wpe_path_reason_of(WPE_PATH_REASON_NO_WRITER);
 case WPE_READ_NO_MEMORY:
  return strerror(ENOMEM);
 case WPE_READ_TOO_LARGE:
  break;
 }
 return strerror(EIO);
}

/**
 * wpe_read_reason - The words of a refusal, as the words owner spells them.
 * @out/@n: the buffer; @o: the outcome.
 * Return: the length written, without the terminator; 0 for no refusal.
 */
int wpe_read_reason(char *out, size_t n, const WpeReadOutcome *o)
{
 if (o->why == WPE_READ_TOO_LARGE)
  return wpe_path_too_large_reason(out, n, o->bound);
 (void)wpe_fmt_shown(out, n, "%s", read_reason_words(o));
 return n > 0 ? (int)strlen(out) : 0;
}

/**
 * wpe_read_say - The sentence a refusal gets.
 * @out/@n: the buffer; @what: the noun, ASCII lowercase; @path: the name;
 * @o: the outcome.
 *
 * A caller with no box (the assistant's pane, the start plan's text) says
 * this in its own sink.  A sentence longer than the buffer ends in "...";
 * wpe_read_say_dup gives it at its real length.
 * Return: the length written, without the terminator.
 */
int wpe_read_say(char *out, size_t n, const char *what, const char *path,
                 const WpeReadOutcome *o)
{
 char reason[WPE_PATH_MSG_MAX];

 if (o->why == WPE_READ_REFUSED_BY_SYSTEM)
  return wpe_path_say_refused(out, n, what, path, o->err);
 (void)wpe_read_reason(reason, sizeof reason, o);
 return wpe_path_say_refused_because(out, n, what, path, reason);
}

/**
 * wpe_read_say_dup - The sentence a refusal gets, at its real length.
 * Used by a box that shows a long path with the reason after it, so the
 * reason is not cut off.
 * Return: the sentence (free it), or NULL when out of memory.
 */
char *wpe_read_say_dup(const char *what, const char *path, const WpeReadOutcome *o)
{
 char reason[WPE_PATH_MSG_MAX];

 if (o->why == WPE_READ_REFUSED_BY_SYSTEM)
  return wpe_path_say_refused_dup(what, path, o->err);
 (void)wpe_read_reason(reason, sizeof reason, o);
 return wpe_path_say_refused_because_dup(what, path, reason);
}

/* ---- the load face ------------------------------------------------------- */

/**
 * read_note_started_one - Record one descriptor number as the editor started with it.
 * @s: its slot; @st: what fstat said of it.
 */
static void read_note_started_one(ReadStarted *s, const struct stat *st)
{
 s->was_open = 1;
 wpe_seen_ident_of(st, &s->ident);
}

/**
 * wpe_read_note_start - Remember which descriptors the editor was started with.
 *
 * Called first in main, before anything opens a descriptor.  Lets a name
 * such as /dev/fd/63 (bash's <(command)) or /dev/stdin be read when it is
 * the data the user started the editor with, and refused when it leads to a
 * pipe the editor itself made later (a server's, a child's): the number was
 * not open at the start.  The 256 looks come before the probe pipe, so a
 * start with descriptor 0 to 2 closed is not mistaken for the probe's.
 */
void wpe_read_note_start(void)
{
 struct stat st;
 int n;

 read_forget_own_fifos();
 memset(read_started, 0, sizeof read_started);
 read_kept_fd = -1;
 for (n = 0; n < WPE_READ_STARTED_MAX; n++)
 {
  if (fstat(n, &st) == 0)
   read_note_started_one(&read_started[n], &st);
 }
 read_probe_pipe();
}

/**
 * wpe_read_note_own_fifo - Record a FIFO the editor made by name.
 * @path: where it is.
 *
 * Lets File > Open refuse the debugger's own FIFOs, which sit on a file
 * system like a user's but carry the editor's talk with its helper.  A path
 * noted again is the same entry: the debugger makes its FIFOs again at every
 * start, and a name is compared with what the path leads to when asked.
 */
void wpe_read_note_own_fifo(const char *path)
{
 char **grown;
 char *copy;
 size_t i;

 for (i = 0; i < read_own_count; i++)
  if (strcmp(read_own_fifos[i], path) == 0)
   return;
 copy = strdup(path);
 grown = realloc(read_own_fifos, (read_own_count + 1) * sizeof *read_own_fifos);
 if (copy == NULL || grown == NULL)
 {
  free(copy);
  if (grown != NULL)
   read_own_fifos = grown;
  return;
 }
 grown[read_own_count++] = copy;
 read_own_fifos = grown;
}

/**
 * wpe_read_stdin_kept - The terminal backend moved the data of descriptor 0.
 * @fd: where the data is now (a number above 2, closed on exec).
 *
 * Lets /dev/stdin mean the data when descriptor 0 has become the terminal
 * the keys come from.
 */
void wpe_read_stdin_kept(int fd)
{
 read_kept_fd = fd;
}

/**
 * read_spelling_number - The descriptor number a name spells, if it spells one.
 * @path: the name.
 *
 * What the user gets: /dev/stdin, /dev/fd/N and /proc/self/fd/N mean the same
 * descriptor on every system, whatever each system's own /dev/stdin is (a
 * character device on the BSDs that stat cannot tell from the pipe behind it).
 * Return: the number, READ_HUGE_NUMBER for one too long to be a descriptor, or
 * READ_NO_NUMBER for any other name.
 */
static int read_spelling_number(const char *path)
{
 const char *digits = NULL;
 int number = 0;
 int count = 0;

 if (strcmp(path, READ_SPELLING_STDIN) == 0)
  return 0;
 if (strncmp(path, READ_SPELLING_DEV_FD, strlen(READ_SPELLING_DEV_FD)) == 0)
  digits = path + strlen(READ_SPELLING_DEV_FD);
 else if (strncmp(path, READ_SPELLING_PROC_FD, strlen(READ_SPELLING_PROC_FD)) == 0)
  digits = path + strlen(READ_SPELLING_PROC_FD);
 if (digits == NULL || *digits == '\0')
  return READ_NO_NUMBER;
 for (; *digits != '\0'; digits++)
 {
  if (*digits < '0' || *digits > '9')
   return READ_NO_NUMBER;
  if (++count > READ_NUMBER_DIGITS_MAX)
   return READ_HUGE_NUMBER;
  number = number * 10 + (*digits - '0');
 }
 return number;
}

/**
 * wpe_read_names_stdin - Does this name mean the standard input the editor started with?
 * @path: the name.
 *
 * Lets the terminal backend know it must keep the data of descriptor 0 apart
 * from the keys before the first key is read.
 * Return: 1 for /dev/stdin, /dev/fd/0 and /proc/self/fd/0, else 0.
 */
int wpe_read_names_stdin(const char *path)
{
 return read_spelling_number(path) == 0;
}

/**
 * read_source_number - The descriptor that holds the data of number @n now.
 * @n: the number a name spelled.
 *
 * Descriptor 0 is the terminal's keys once the backend moved the data off it.
 * Return: the number to look at.
 */
static int read_source_number(int n)
{
 if (n == 0 && read_kept_fd >= 0)
  return read_kept_fd;
 return n;
}

/**
 * read_number_is_taken - Did the reader already take this start descriptor?
 * @n: the number.
 */
static int read_number_is_taken(int n)
{
 return n >= 0 && n < WPE_READ_STARTED_MAX && read_started[n].was_open && read_started[n].taken;
}

/**
 * read_started_with - Is this the descriptor the editor was started with at @n?
 * @n: the number; @st: what fstat says of it now.
 *
 * The guard goes by the number: the editor closes a number it was started with
 * only in read_adopt, which marks it taken.  Where the object had an identity
 * at the start it is also compared now, as a second check.
 *
 * Premise no tool enforces: on NetBSD and OpenBSD, where a pipe has no
 * identity, this number rule is the only guard against a number that another
 * pipe took.  It holds only while no other code closes or replaces a start
 * number.  Nothing scans for such a close or dup2 today; the premise is kept
 * by review.  Revisit when any code other than read_adopt closes or replaces
 * a start number (the terminal backend moving descriptor 0 is the expected
 * first): then add a scan for it beside the read owner's clauses.
 * Return: 1 when it is.
 */
static int read_started_with(int n, const struct stat *st)
{
 const ReadStarted *s;
 WpeSeenIdent now;

 if (n < 0 || n >= WPE_READ_STARTED_MAX)
  return 0;
 s = &read_started[n];
 if (!s->was_open || s->taken)
  return 0;
 if (!wpe_seen_ident_known(&s->ident))
  return 1;
 wpe_seen_ident_of(st, &now);
 return wpe_seen_ident_same(&now, &s->ident);
}

/**
 * read_stat_is_tty - Is the object a terminal?
 * @fd: the descriptor; @st: its stat.
 */
static int read_stat_is_tty(int fd, const struct stat *st)
{
 return S_ISCHR(st->st_mode) && isatty(fd);
}

/**
 * read_start_refuses - Refuse a descriptor number the editor was not started with.
 * @n: the number a name spelled; @src: the descriptor that holds it now; @o: the outcome.
 *
 * What the user gets: a name that leads to a pipe the editor made later is
 * refused as "a pipe", and a descriptor already read once says what the system
 * says of a closed one, whatever holds the number now.
 * Return: 0 when it is a start descriptor not taken, else -1 with the outcome set.
 */
static int read_start_refuses(int n, int src, WpeReadOutcome *o)
{
 struct stat st;

 if (read_number_is_taken(n))
 {
  read_note_system(o, EBADF);
  return -1;
 }
 if (fstat(src, &st) != 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 if (read_started_with(n, &st))
  return 0;
 if (S_ISREG(st.st_mode))
 {
  read_note_system(o, EBADF);   /* a file the editor opened itself: not its start data */
  return -1;
 }
 read_note_not_a_file(o, st.st_mode, read_stat_is_tty(src, &st), 0);
 return -1;
}

/**
 * read_is_output - Is this descriptor one the editor writes its screen or its
 * messages to, or one that only takes bytes?
 * @n: the number a name spelled; @src: the descriptor holding it now; @st: its stat.
 *
 * Lets `xwpe /dev/fd/1 | cat` and `xwpe /dev/fd/2 2>&1 | cat` keep their
 * output on every system.  An access mode of O_WRONLY is an output whatever
 * the object and the number.  Where the system does not tell the writing end
 * of a pipe (FreeBSD, OpenBSD: both ends say two-way), a pipe at number 1 or 2
 * is also an output, because /dev/null would replace a standard output that
 * is a pipe.  A pipe's read end at 3 and above, or at 0, is data.
 * Return: 1 when it is an output.
 */
static int read_is_output(int n, int src, const struct stat *st)
{
 int mode = read_access_mode(src, S_ISFIFO(st->st_mode));

 if (mode < 0 || mode == O_WRONLY)
  return 1;
 if (!S_ISFIFO(st->st_mode) || read_pipe_ends_told())
  return 0;
 return n == STDOUT_FILENO || n == STDERR_FILENO;
}

/**
 * read_judge_own - Judge a descriptor the editor was started with.
 * @n: the number a name spelled; @src: the descriptor; @o: the outcome.
 *
 * A terminal, a device, a socket and a folder are refused with their kind, and
 * an output is refused as a bad descriptor, so `xwpe /dev/fd/1 | cat` does not
 * lose its output.  A pipe and a regular file go on.
 * Return: 0, or -1 with the outcome set.
 */
static int read_judge_own(int n, int src, WpeReadOutcome *o)
{
 struct stat st;

 if (fstat(src, &st) != 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 if (!S_ISREG(st.st_mode) && !S_ISFIFO(st.st_mode))
 {
  read_note_not_a_file(o, st.st_mode, read_stat_is_tty(src, &st), 0);
  return -1;
 }
 if (read_is_output(n, src, &st))
 {
  read_note_system(o, EBADF);
  return -1;
 }
 read_note_stat(o, &st);
 return 0;
}

/**
 * read_dup_above_low - Copy a descriptor to a number above 2, closed on exec.
 * @n: the descriptor.
 * Return: the copy, or -1 with errno set.
 */
static int read_dup_above_low(int n)
{
#ifdef F_DUPFD_CLOEXEC
 return fcntl(n, F_DUPFD_CLOEXEC, READ_LOW_DESCRIPTORS);
#else
 int held = fcntl(n, F_DUPFD, READ_LOW_DESCRIPTORS);

 if (held >= 0)
  (void)fcntl(held, F_SETFD, FD_CLOEXEC);
 return held;
#endif
}

/**
 * read_move_above_low - Take descriptor 0, 1 or 2 away from the editor's start.
 * @n: the number; @ask: the ask; @o: the outcome.
 *
 * What the user gets: no child of the editor inherits the pipe, and no later
 * open takes a number that standard error or output still writes to, because
 * /dev/null takes the place of the descriptor moved.
 * Return: the descriptor now holding the data (above 2), or -1 with the outcome set.
 */
static int read_move_above_low(int n, const WpeReadAsk *ask, WpeReadOutcome *o)
{
 int held = read_dup_above_low(n);
 int quiet;
 int err;

 if (held < 0)
 {
  read_note_system(o, errno);
  return -1;
 }
 quiet = read_target_open_fd(READ_NULL_DEVICE, ask, 0);
 if (quiet < 0 || dup2(quiet, n) < 0)
 {
  err = errno;
  if (quiet >= 0)
   close(quiet);
  close(held);
  read_note_system(o, err);
  return -1;
 }
 close(quiet);
 return held;
}

/**
 * read_deliver_pipe - Hand a pipe to the caller, non-blocking and closed on exec.
 * @held: the descriptor; @fd: receives it; @o: the outcome.
 * Return: 0, or -1 with the outcome set and the descriptor closed.
 */
static int read_deliver_pipe(int held, int *fd, WpeReadOutcome *o)
{
 int flags = fcntl(held, F_GETFL);

 if (flags < 0 || fcntl(held, F_SETFL, flags | O_NONBLOCK) != 0)
 {
  read_note_system(o, errno);
  close(held);
  return -1;
 }
 *fd = held;
 return 0;
}

/**
 * read_deliver - Hand what the editor was started with to the caller.
 * @held: the descriptor; @fp, @fd: receive the stream or the descriptor; @o: the outcome.
 *
 * A pipe goes as a descriptor for the event loop's reader; a regular file as
 * a stream, read as any file.
 * Return: 0, or -1 with the outcome set and the descriptor closed.
 */
static int read_deliver(int held, FILE **fp, int *fd, WpeReadOutcome *o)
{
 (void)fcntl(held, F_SETFD, FD_CLOEXEC);
 (void)wpe_seen_look_fd(held, &o->seen);
 o->stream = 1;
 if (S_ISFIFO(o->mode))
  return read_deliver_pipe(held, fd, o);
 *fp = read_stream_of_descriptor(held, o);
 return *fp == NULL ? -1 : 0;
}

/**
 * read_adopt - Make a start descriptor the caller's, moving it, never copying.
 * @n: the number a name spelled; @src: the descriptor holding the data now;
 * @ask: the ask; @fp, @fd: receive the stream or the descriptor; @o: the outcome.
 *
 * What the user gets: closing what comes back really ends a pipe for its
 * writer, so `yes` stops when the user presses Esc.  Number 0, 1 or 2 is
 * refilled with /dev/null in every backend.  When the terminal backend kept
 * the data of descriptor 0 apart, that kept descriptor is the one taken.
 * Return: 0, or -1 with the outcome set.
 */
static int read_adopt(int n, int src, const WpeReadAsk *ask, FILE **fp, int *fd,
                      WpeReadOutcome *o)
{
 int held = src;

 if (src == n && n < READ_LOW_DESCRIPTORS)
 {
  held = read_move_above_low(n, ask, o);
  if (held < 0)
   return -1;
 }
 if (n < WPE_READ_STARTED_MAX)
  read_started[n].taken = 1;
 if (src != n)
  read_kept_fd = -1;
 return read_deliver(held, fp, fd, o);
}

/**
 * read_load_own - Load the descriptor a name spells.
 * @ask: the ask; @n: the number a name spelled; @fp, @fd: receive the stream or
 * the descriptor; @o: the outcome.
 *
 * What the user gets: the three spellings mean the descriptor the editor was
 * started with, whether or not this system serves /dev/fd (FreeBSD without
 * fdescfs does not).  The object is asked of descriptor @n by fstat, never of
 * a name, because a system's /dev/stdin may be a character device that is not
 * the pipe behind it.  No name reaches this function or anything it calls.
 * Return: 0, or -1 with the outcome set.
 */
static int read_load_own(const WpeReadAsk *ask, int n, FILE **fp, int *fd,
                         WpeReadOutcome *o)
{
 int src = read_source_number(n);

 if (read_start_refuses(n, src, o) != 0)
  return -1;
 if (read_judge_own(n, src, o) != 0)
  return -1;
 return read_adopt(n, src, ask, fp, fd, o);
}

/**
 * read_load_named - Load a name that is no descriptor spelling.
 * @ask: the ask; @path: the name; @fp, @fd: receive the stream or the descriptor; @o: the outcome.
 *
 * A regular file comes back as a stream, as any file; a FIFO with a name on a
 * file system comes back as a non-blocking descriptor.
 * Return: 0, or -1 with the outcome set.
 */
static int read_load_named(const WpeReadAsk *ask, const char *path, FILE **fp, int *fd,
                           WpeReadOutcome *o)
{
 int held = read_begin(path, ask, 0, o);

 if (held < 0)
  return -1;
 if (S_ISFIFO(o->mode))
 {
  o->stream = 1;
  *fd = held;
  return 0;
 }
 *fp = read_stream_of_descriptor(held, o);
 return *fp == NULL ? -1 : 0;
}

/**
 * read_load_ask - What the user's own open of a file asks for.
 * @what: the noun of the refusal sentence.
 *
 * No bound, a link followed, and a FIFO accepted besides a regular file.
 * Return: the ask.
 */
static WpeReadAsk read_load_ask(const char *what)
{
 WpeReadAsk ask = WPE_READ_ASK_LOAD(what);

 ask.kinds |= WPE_READ_KIND_PIPE;
 return ask;
}

/**
 * wpe_read_load_open - Open what the user named on File > Open or the command line.
 * @path: the name; @what: the noun of a refusal; @fp, @fd: receive the stream
 * or the descriptor; @o: the outcome.
 *
 * Lets the user open a regular file, a FIFO, bash's <(command), /dev/stdin or
 * /dev/fd/N without the editor ever waiting for a writer or taking the keys
 * from a terminal.  Exactly one of *@fp and *@fd is set on success.  A socket,
 * a device, a terminal and a folder are refused with their kind.
 * Return: 0, or -1 with the outcome set.
 */
int wpe_read_load_open(const char *path, const char *what, FILE **fp, int *fd,
                       WpeReadOutcome *o)
{
 WpeReadAsk ask = read_load_ask(what);
 int number = read_spelling_number(path);

 memset(o, 0, sizeof *o);
 o->why = WPE_READ_DONE;
 *fp = NULL;
 *fd = -1;
 if (number != READ_NO_NUMBER)
  return read_load_own(&ask, number, fp, fd, o);
 return read_load_named(&ask, path, fp, fd, o);
}
