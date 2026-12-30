/* we_walk.c -- see we_walk.h.
 *
 * Between the fork and its _exit a child makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  All its memory is one
 * WalkRoom the editor made before the fork.  It never enters a mount other
 * than its own: it hands the place back, and the editor sends another child.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include "we_child.h"
#include "we_far.h"
#include "we_fdloop.h"
#include "we_path.h"
#define WPE_PLATFORM_WANTS_FOLDER_WAY
#define WPE_PLATFORM_WANTS_MOUNT_TABLE
#include "we_platform.h"
#include "we_seen.h"
#include "we_walk.h"

/* Where the table of mounts is a list, a mount point is found in it by its whole name. */
#if WPE_PLATFORM_MOUNT_LIST
# define WALK_TELLS_MOUNTS 1
#elif WPE_PLATFORM_STATX_BTIME && defined(AT_STATX_DONT_SYNC) && defined(STATX_ATTR_MOUNT_ROOT)
# define WALK_TELLS_MOUNTS 1
#else
# define WALK_TELLS_MOUNTS 0
#endif

/* A list may miss a mount too: a name longer than its field (90 bytes on OpenBSD), more mounts
   than a child keeps, one that is being taken away. */
#define WALK_MAY_MISS (!WALK_TELLS_MOUNTS || WPE_PLATFORM_MOUNT_LIST)

/* Some systems (Solaris, AIX) say no kind in a folder's entry: each one is looked at. */
#ifdef DT_UNKNOWN
# define WALK_TYPE_OF(entry) ((entry)->d_type)
#else
# define DT_UNKNOWN 0
# define DT_DIR     4
# define DT_REG     8
# define DT_LNK     10
# define WALK_TYPE_OF(entry) DT_UNKNOWN
#endif

#define WALK_TRUST_MAX   4      /* mounts one child may pass through */
#define WALK_SHUT_MAX    16      /* silent folders one child is told of */
#define WALK_LINKS_MAX   40     /* links followed in one path, as the kernel does */
#define WALK_ENTRIES     32768   /* bytes of a folder read at once */
#define WALK_OUT         16384   /* bytes kept before a write */
#define WALK_PATH_ROOM   (9 * 256)       /* bytes for a folder's path, eight deep below another, each of the longest name */
#define WALK_BEAT_MS     500    /* a child at work says so this often */
#define WALK_TICK_MS     100     /* the list is shown again this often at most */
#define WALK_ASLEEP_MS   100     /* a child quiet for so long may sleep in the kernel */
#define WALK_WATCHED_MAX 8       /* children the editor's loop reads; the tick reads the others */
#define WALK_PIECES      8       /* pieces the tick reads from one child before the next one's turn */

/* What a record of a child says. */
#define WALK_SAYS_FILE   'f'     /* a file of the list */
#define WALK_SAYS_MOUNT  'm'     /* a folder that is another mount */
#define WALK_SAYS_LINK   'l'     /* a link whose way leads into another mount */
#define WALK_SAYS_LOST   'x'     /* a place no child can be sent to */
#define WALK_SAYS_CROWD  'w'     /* more folders than may be looked through; the walk goes on with those it has */
#define WALK_SAYS_CUT    'c'     /* so many names as the list may have: the walk ends */
#define WALK_SAYS_AT     'a'     /* the folder it goes to now, where mounts cannot be told */
#define WALK_SAYS_SHUT   's'     /* a folder left out, since children sleep there already */
#define WALK_SAYS_BEAT   'b'     /* still at work */
#define WALK_SAYS_END    'e'     /* through */

/** The mounts a child may pass through, by device number. */
typedef struct {
 unsigned long long dev[WALK_TRUST_MAX];
 unsigned long long n;           /* as wide as the rest: two are compared byte by byte */
} WalkTrust;

/** The head of a record; the path follows without its end. */
typedef struct {
 unsigned short len;
 char says;
 WalkTrust trust;                /* of a place handed back: what its child may pass through */
} WalkHead;

/* ---- in the child ---------------------------------------------------------- */

/** All the memory of a child. */
typedef struct {
 WpeWalkBounds may;
 WalkTrust trust;
 int wr;
 long wrote_ms;                  /* when it last said something */
 size_t nfiles, nfolders, used;
 int cut, crowded;
 size_t out_n;
 char out[WALK_OUT];
 char path[WPE_PATH_SIZE], part[WPE_PATH_SIZE], rest[WPE_PATH_SIZE], target[WPE_PATH_SIZE];
 long long entries[WALK_ENTRIES / sizeof(long long)];    /* aligned as the kernel's records are */
 const char *shut[WALK_SHUT_MAX];        /* folders nobody may be sent to, whole paths of the editor's memory */
 int nshut;
 char here[WPE_PATH_SIZE];       /* the working folder, for those; "" for the root where the table is a list */
 char where[WPE_PATH_SIZE];      /* the whole name a link's way has come to, where the table is a list */
 size_t *folder;                 /* where in @names each folder of the queue begins */
 char *names;
 size_t names_size;
} WalkRoom;

/** What walk_look found under a name. */
typedef struct {
 mode_t mode;
 int is_mount;
 unsigned long long dev;
} WalkLook;

/** walk_ms - The monotonic clock in milliseconds. */
static long walk_ms(void)
{
 struct timespec t;

 clock_gettime(CLOCK_MONOTONIC, &t);
 return(t.tv_sec * 1000L + t.tv_nsec / 1000000L);
}

/** walk_flush - In the child: send what is kept.  Nobody reads any more: it ends. */
static void walk_flush(WalkRoom *r)
{
 size_t at = 0;
 ssize_t put;

 if (r->out_n == 0)
  return;
 while (at < r->out_n)
 {
  put = write(r->wr, r->out + at, r->out_n - at);
  if (put < 0)
   _exit(1);
  at += (size_t)put;
 }
 r->out_n = 0;
 r->wrote_ms = walk_ms();
}

/** walk_say - In the child: one record, @path being "" for one that names nothing. */
static void walk_say(WalkRoom *r, char says, const char *path, const WalkTrust *trust)
{
 WalkHead h;

 memset(&h, 0, sizeof h);
 h.says = says;
 h.len = (unsigned short)strlen(path);
 if (trust != NULL)
  h.trust = *trust;
 if (r->out_n + sizeof h + h.len > sizeof r->out)
  walk_flush(r);
 memcpy(r->out + r->out_n, &h, sizeof h);
 memcpy(r->out + r->out_n + sizeof h, path, h.len);
 r->out_n += sizeof h + h.len;
}

/** walk_before_wait - In the child: the next call may never return, so what was
 * found goes out first; a long work with nothing found says that it goes on. */
static void walk_before_wait(WalkRoom *r)
{
 if (r->out_n == 0 && walk_ms() - r->wrote_ms >= WALK_BEAT_MS)
  walk_say(r, WALK_SAYS_BEAT, "", NULL);
 walk_flush(r);
}

/** walk_look - In the child: what @leaf of the folder @at is, a link as a link, without
 * a word to the mount that may stand there.  @folder, @rest: its whole name in two parts, for
 * the table that is a list (wpe_seen_taken_mount).  Return: 0, -1 when it cannot be told. */
static int walk_look(int at, const char *leaf, int flags, const char *folder, const char *rest, WalkLook *l)
{
#if WPE_PLATFORM_MOUNT_LIST
 struct stat st;

 l->dev = wpe_seen_taken_mount(folder, rest);
 l->is_mount = (l->dev != 0);
 l->mode = S_IFDIR;
 if (l->is_mount)
  return(0);
 if (fstatat(at, leaf, &st, flags | AT_SYMLINK_NOFOLLOW) != 0)
  return(-1);
 l->mode = st.st_mode;
#elif WALK_TELLS_MOUNTS
 struct statx sx;

 (void)folder; (void)rest;
 if (statx(at, leaf, flags | AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC, STATX_BASIC_STATS, &sx) != 0)
  return(-1);
 l->mode = sx.stx_mode;
 l->is_mount = (sx.stx_attributes & STATX_ATTR_MOUNT_ROOT) != 0;
 l->dev = ((unsigned long long)sx.stx_dev_major << 32) | sx.stx_dev_minor;
#else
 struct stat st;

 (void)folder; (void)rest;
 if (fstatat(at, leaf, &st, flags | AT_SYMLINK_NOFOLLOW) != 0)
  return(-1);
 l->mode = st.st_mode;
 l->is_mount = 0;
 l->dev = 0;
#endif
 return(0);
}

#if WALK_TELLS_MOUNTS
/** walk_trusts - Is the mount @dev one this child passes through? */
static int walk_trusts(const WalkTrust *t, unsigned long long dev)
{
 unsigned long long i;

 for (i = 0; i < t->n; i++)
  if (t->dev[i] == dev)
   return(1);
 return(0);
}

/** walk_trust_more - Let the mount @dev be passed through too.  Return: 0 when there are too many. */
static int walk_trust_more(WalkTrust *t, unsigned long long dev)
{
 if (walk_trusts(t, dev))
  return(1);
 if (t->n >= WALK_TRUST_MAX)
  return(0);
 t->dev[t->n++] = dev;
 return(1);
}

/** walk_hand_back - In the child: @path leads into the mount @dev, which is another child's.
 *
 * Mounts may lie in each other deeper than a child can remember them: the child of
 * a folder then trusts that folder's mount alone.  A link has no such way out, since
 * its child would hand it back again and again: it is lost, and that is said. */
static void walk_hand_back(WalkRoom *r, char says, const char *path, unsigned long long dev)
{
 WalkTrust t = r->trust;

 if (!walk_trust_more(&t, dev))
 {
  if (says == WALK_SAYS_LINK)
  {
   walk_say(r, WALK_SAYS_LOST, "", NULL);
   return;
  }
  memset(&t, 0, sizeof t);
  (void)walk_trust_more(&t, dev);
 }
 walk_say(r, says, path, &t);
}

/** walk_next_part - Take the first part of @rest off into @part.  Return: 0 when there is none. */
static int walk_next_part(char *rest, char *part)
{
 size_t skip = strspn(rest, "/"), len = strcspn(rest + skip, "/");

 if (len == 0)
  return(0);
 memcpy(part, rest + skip, len);
 part[len] = '\0';
 memmove(rest, rest + skip + len, strlen(rest + skip + len) + 1);
 return(1);
}

/** walk_link_before - Put what the link @part of the folder @at leads to before the rest of
 * the way.  Return: 0 when nothing can be found behind it. */
static int walk_link_before(WalkRoom *r, int at)
{
 ssize_t len = readlinkat(at, r->part, r->target, sizeof r->target);
 size_t rest = strlen(r->rest);

 if (len <= 0 || (size_t)len + rest + 1 >= sizeof r->rest)
  return(0);
 memmove(r->rest + len + 1, r->rest, rest + 1);
 memcpy(r->rest, r->target, (size_t)len);
 r->rest[len] = '/';
 return(1);
}

/** walk_where_begins - The way of a link starts in a folder: the working one and what stands
 * before @name in @whole. */
static void walk_where_begins(WalkRoom *r, const char *name, const char *whole)
{
 size_t len = strlen(r->here), before = strlen(whole) - strlen(name);

 memcpy(r->where, r->here, len + 1);
 if (before > 0 && len + before < sizeof r->where)
 {
  r->where[len] = '/';
  memcpy(r->where + len + 1, whole, before - 1);
  r->where[len + before] = '\0';
 }
}

/** walk_where_goes - The way takes the part @part: the name the table of mounts is asked for. */
static void walk_where_goes(WalkRoom *r, const char *part)
{
 size_t len = strlen(r->where), more = strlen(part);
 char *slash;

 if (strcmp(part, ".") == 0)
  return;
 if (strcmp(part, "..") == 0)
 {
  slash = strrchr(r->where, '/');
  if (slash != NULL)
   *slash = '\0';
  return;
 }
 if (len + more + 1 >= sizeof r->where)
  return;
 r->where[len] = '/';
 memcpy(r->where + len + 1, part, more + 1);
}
#endif

/**
 * walk_leads_to_file - In the child: does @name of the folder @at lead to a file?
 * @whole: its path from the working folder, for a place that is handed back.
 *
 * The way is gone part by part, since a link may lead into a mount that never
 * answers: it is handed back there, before that mount is asked anything.
 * Return: 1 for a regular file.
 */
static int walk_leads_to_file(WalkRoom *r, int at, const char *name, const char *whole)
{
#if WALK_TELLS_MOUNTS
 WalkLook l;
 int cur = at, next, links = 0, is = 0;

 if (strlen(name) >= sizeof r->rest)
  return(0);
 memcpy(r->rest, name, strlen(name) + 1);
 walk_where_begins(r, name, whole);
 while (walk_next_part(r->rest, r->part))
 {
  walk_where_goes(r, r->part);
  if (walk_look(cur, r->part, 0, r->where, "", &l) != 0)
   break;
  if (l.is_mount && !walk_trusts(&r->trust, l.dev))
  {
   walk_hand_back(r, WALK_SAYS_LINK, whole, l.dev);
   break;
  }
  if (S_ISLNK(l.mode))
  {
   if (++links > WALK_LINKS_MAX || !walk_link_before(r, cur))
    break;
   walk_where_goes(r, "..");             /* what it leads to is read from the folder it stands in */
   if (r->rest[0] != '/')
    continue;
   r->where[0] = '\0';
   next = open("/", WPE_PLATFORM_FOLDER_WAY | O_DIRECTORY | O_CLOEXEC);
  }
  else if (S_ISDIR(l.mode))
   next = openat(cur, r->part, WPE_PLATFORM_FOLDER_WAY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  else
  {
   is = (S_ISREG(l.mode) && r->rest[strspn(r->rest, "/")] == '\0');
   break;
  }
  if (cur != at)
   close(cur);
  cur = next;
  if (cur < 0)
   return(0);
 }
 if (cur != at)
  close(cur);
 return(is);
#else
 struct stat st;

 (void)r; (void)whole;
 return(fstatat(at, name, &st, 0) == 0 && S_ISREG(st.st_mode));
#endif
}

/** walk_depth - How many folders deep a path is. */
static int walk_depth(const char *path)
{
 int d = 0;

 for (; *path != '\0'; path++)
  if (*path == '/')
   d++;
 return(d);
}

/** walk_take_file - In the child: @r->path is a file of the list. */
static void walk_take_file(WalkRoom *r)
{
 if (r->nfiles >= r->may.files)
 {
  r->cut = 1;
  return;
 }
 r->nfiles++;
 walk_say(r, WALK_SAYS_FILE, r->path, NULL);
}

/** walk_take_folder - In the child: @r->path, @name of the folder @at, is a folder to look through. */
static void walk_take_folder(WalkRoom *r, int at, const char *name)
{
 size_t len = strlen(r->path) + 1;
#if WALK_TELLS_MOUNTS
 WalkLook l;

 if (walk_look(at, name, 0, r->here, r->path, &l) == 0 && l.is_mount && !walk_trusts(&r->trust, l.dev))
 {
  walk_hand_back(r, WALK_SAYS_MOUNT, r->path, l.dev);
  return;
 }
#else
 (void)at; (void)name;          /* a look could sleep at a dead mount: the rest of this folder comes first */
#endif
 if (r->nfolders >= r->may.folders || r->used + len > r->names_size)
 {
  if (!r->crowded)
   walk_say(r, WALK_SAYS_CROWD, "", NULL);
  r->crowded = 1;
  return;
 }
 memcpy(r->names + r->used, r->path, len);
 r->folder[r->nfolders++] = r->used;
 r->used += len;
}

/** walk_kind_of_type - The kind a folder's entry says it is, 0 when it says none. */
static mode_t walk_kind_of_type(int type)
{
 if (type == DT_REG)
  return(S_IFREG);
 if (type == DT_DIR)
  return(S_IFDIR);
 if (type == DT_LNK)
  return(S_IFLNK);
 return(type == DT_UNKNOWN ? 0 : S_IFIFO);        /* the rest is nothing a list has */
}

/**
 * walk_entry - In the child: take one entry of a folder.
 * @at: the open folder; @dir_len: how much of @r->path names it, with its slash;
 * @deep: may a folder in it be looked through?
 *
 * Hidden names (.git) and the usual dependency tree would bury the files the
 * user means.  A link to a file counts as that file.
 */
static void walk_entry(WalkRoom *r, int at, size_t dir_len, int deep, const char *name, int type)
{
 mode_t kind = walk_kind_of_type(type);
 size_t len = strlen(name);
 WalkLook l;

 if (name[0] == '.' || dir_len + len >= sizeof r->path)
  return;
 if (kind == 0 || S_ISLNK(kind))
  walk_before_wait(r);                             /* each look may take a slow disk's time, or never end */
 memcpy(r->path + dir_len, name, len + 1);
 if (kind == 0 && walk_look(at, name, 0, r->here, r->path, &l) == 0)
  kind = l.mode & S_IFMT;
 if (S_ISREG(kind) || (S_ISLNK(kind) && walk_leads_to_file(r, at, name, r->path)))
  walk_take_file(r);
 else if (S_ISDIR(kind) && deep && strcmp(name, "node_modules") != 0)
  walk_take_folder(r, at, name);
}

#if WPE_PLATFORM_GETDENTS64
/** walk_entries - In the child: take every entry of the folder @fd, and close it. */
static void walk_entries(WalkRoom *r, int fd, size_t dir_len, int deep)
{
 const char *all = (const char *)r->entries;
 long got, at;

 for (;;)
 {
  walk_before_wait(r);
  got = wpe_platform_getdents(fd, r->entries, sizeof r->entries);
  if (got <= 0)
   break;
  for (at = 0; at < got && !r->cut;)
  {
   const struct wpe_platform_dirent *e = (const struct wpe_platform_dirent *)(all + at);

   walk_entry(r, fd, dir_len, deep, e->name, e->type);
   at += e->len;
  }
  if (r->cut)
   break;
 }
 close(fd);
}
#else
/* The libc's own reader allocates.  The systems that come here make their
   allocator ready for a fork, so it holds no lock in the child. */
static void walk_entries(WalkRoom *r, int fd, size_t dir_len, int deep)
{
 DIR *d = fdopendir(fd);
 struct dirent *e;

 if (d == NULL)
 {
  close(fd);
  return;
 }
 walk_before_wait(r);
 while (!r->cut && (e = readdir(d)) != NULL)
  walk_entry(r, fd, dir_len, deep, e->d_name, WALK_TYPE_OF(e));
 closedir(d);
}
#endif

/** walk_is_shut - In the child: do children of earlier looks sleep in the folder @dir, as many as may? */
static int walk_is_shut(const WalkRoom *r, const char *dir)
{
 size_t len = strlen(r->here);
 int i;

 for (i = 0; i < r->nshut; i++)
  if (strncmp(r->shut[i], r->here, len) == 0 && r->shut[i][len] == '/' && strcmp(r->shut[i] + len + 1, dir) == 0)
   return(1);
 return(0);
}

/** walk_announce - In the child: say that @dir comes next.  Return: 0 when it is to be left out.
 *
 * Where a mount cannot be told, one child goes through all of them.  The editor then
 * remembers the folder it fell asleep in and not the project, and the looks after a few
 * pass that folder by: a dead mount costs the files behind it a few times, not for ever. */
static int walk_announce(WalkRoom *r, const char *dir)
{
 if (!WALK_MAY_MISS || dir[0] == '\0')
  return(1);
 if (walk_is_shut(r, dir))
 {
  walk_say(r, WALK_SAYS_SHUT, "", NULL);
  return(0);
 }
 walk_say(r, WALK_SAYS_AT, dir, NULL);
 return(1);
}

/** walk_folder - In the child: take the folder @dir, "" for the working folder.
 *
 * The top is the user's own; a link met below it is a link, and is never entered. */
static void walk_folder(WalkRoom *r, const char *dir)
{
 int flags = O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_CLOEXEC | (dir[0] == '\0' ? 0 : O_NOFOLLOW);
 size_t len = strlen(dir);
 int deep = walk_depth(dir) < r->may.depth;
 WalkLook l;
 int fd;

 if (!walk_announce(r, dir))
  return;
 walk_before_wait(r);
 fd = openat(AT_FDCWD, dir[0] == '\0' ? "." : dir, flags);
 if (fd < 0)
  return;
#if WPE_PLATFORM_MOUNT_LIST
 l.dev = wpe_seen_taken_mount(r->here, dir);
 if (l.dev != 0 && r->trust.n < WALK_TRUST_MAX)
  (void)walk_trust_more(&r->trust, l.dev);
#elif WALK_TELLS_MOUNTS
 if (r->trust.n < WALK_TRUST_MAX && walk_look(fd, "", AT_EMPTY_PATH, "", "", &l) == 0)
  (void)walk_trust_more(&r->trust, l.dev);
#else
 (void)l;
#endif
 memcpy(r->path, dir, len);
 if (len > 0)
  r->path[len++] = '/';
 walk_entries(r, fd, len, deep);
}

/**
 * wpe_walk_child - In the child: walk, and say what is found.
 * @r: its memory; @place: the folder to begin with, NULL when the queue holds links;
 * @wr: where the records go.
 *
 * Entered with every signal held: the editor's handlers are taken away first,
 * so none of them runs in here.
 */
static __attribute__((noinline)) void wpe_walk_child(WalkRoom *r, const char *place, int wr)
{
 sigset_t none;
 size_t head;
 int sig;

 for (sig = 1; sig < NSIG; sig++)
  (void)signal(sig, SIG_DFL);
 sigemptyset(&none);
 sigprocmask(SIG_SETMASK, &none, NULL);
 if (dup2(wr, 0) < 0)
  _exit(1);
 wpe_child_close_from(1);
#if WPE_PLATFORM_MOUNT_LIST
 wpe_seen_mounts_take();
#endif
 r->wr = 0;
 r->wrote_ms = walk_ms();
 if (place != NULL)
  walk_folder(r, place);
 for (head = 0; head < r->nfolders && !r->cut; head++)
 {
  if (place != NULL)
  {
   walk_folder(r, r->names + r->folder[head]);
   continue;
  }
  walk_before_wait(r);
  memcpy(r->path, r->names + r->folder[head], strlen(r->names + r->folder[head]) + 1);
  if (walk_leads_to_file(r, AT_FDCWD, r->path, r->path))
   walk_take_file(r);
 }
 walk_say(r, r->cut ? WALK_SAYS_CUT : WALK_SAYS_END, "", NULL);
 walk_flush(r);
 _exit(0);
}

/* ---- in the editor ---------------------------------------------------------- */

/** A link handed back, waiting for the child that goes to its mount. */
typedef struct WalkLink {
 struct WalkLink *next;
 WalkTrust trust;
 char path[];
} WalkLink;

/** One child and what it said. */
typedef struct WalkChild {
 struct WalkChild *next;
 WpeWalk *walk;
 pid_t pid;                      /* -1: its walk is over */
 int rd;
 char *place;                    /* where it began, or is now as far as it says; the name it is remembered by */
 long sent, heard;
 WalkLink *links, **last_link;   /* handed back by it; where the next one is hung */
 int watched;                    /* the loop reads it; else walk_tick does */
 size_t have;
 char said[WALK_OUT * 2];
} WalkChild;

struct WpeWalk {
 WpeWalkBounds may;
 char **names;
 size_t nnames;
 int sorted, cut;
 int crowded;                    /* there were more folders than are looked through */
 int left_out;                   /* a silent folder nobody more is sent to */
 int unread;                     /* a place not read for another reason */
 int fresh;                      /* something came since the last time it was shown */
 int was_silent;
 int nwatched;
 WalkChild *children;
 void (*changed)(void *data);
 void *data;
 int serving, timer;
};

static void walk_readable(int fd, void *data);

/** walk_lose - A place will not be in the list; @why is the flag of @w that says so. */
static void walk_lose(WpeWalk *w, int *why)
{
 *why = 1;
 w->fresh = 1;
}

/** walk_room - The memory for a child with what is left of the bounds; one block.
 * @folders, @names: so many places in its queue, and so many bytes for their paths. */
static WalkRoom *walk_room(const WpeWalk *w, size_t folders, size_t names)
{
 WalkRoom *r = calloc(1, sizeof *r + folders * sizeof *r->folder + names);   /* pages nobody touches cost nothing */

 if (r == NULL)
  return(NULL);
 r->may = w->may;
 r->may.files = w->may.files - w->nnames;
 r->folder = (size_t *)(r + 1);
 r->names = (char *)(r->folder + folders);
 r->names_size = names;
 if (WALK_MAY_MISS && getcwd(r->here, sizeof r->here) != NULL)
  r->nshut = wpe_far_shut_places(r->shut, WALK_SHUT_MAX);
#if WPE_PLATFORM_MOUNT_LIST
 if (getcwd(r->here, sizeof r->here) == NULL)
  memcpy(r->here, ".", 2);                   /* a removed folder: no mount point begins so */
 else if (strcmp(r->here, "/") == 0)
  r->here[0] = '\0';
#endif
 return(r);
}

/** walk_fork - Fork the child that walks from @place, its records coming on @wr.  Return: its number, or -1. */
static pid_t walk_fork(WalkRoom *r, const char *place, int wr)
{
 sigset_t all, held;
 pid_t pid;

 sigfillset(&all);
 pthread_sigmask(SIG_BLOCK, &all, &held);
 pid = fork();
 if (pid == 0)
  wpe_walk_child(r, place, wr);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return(pid);
}

/** walk_watch - Have the editor's loop read the child @c.
 *
 * The loop has a few places, for the assistant and the debugger too: past
 * WALK_WATCHED_MAX, and when it has none left, walk_tick reads the child. */
static void walk_watch(WalkChild *c)
{
 if (c->walk->nwatched >= WALK_WATCHED_MAX || wpe_fd_add(c->rd, POLLIN, walk_readable, c) != 0)
  return;
 c->watched = 1;
 c->walk->nwatched++;
}

/** walk_unwatch - The loop reads @c no more. */
static void walk_unwatch(WalkChild *c)
{
 if (!c->watched)
  return;
 wpe_fd_del(c->rd);
 c->watched = 0;
 c->walk->nwatched--;
}

/**
 * walk_send - Send a child to @place.
 * @r: its memory, given back here; @links: is @place the first of the links in its queue?
 *
 * Where the children of earlier looks still sleep, the owner of those tells
 * whether one more may go; else the place is left out and the list says so.
 */
static void walk_send(WpeWalk *w, WalkRoom *r, const char *place, int links)
{
 WalkChild *c = calloc(1, sizeof *c);
 int p[2] = {-1, -1};
 int may = wpe_far_may_send(place);

 if (c != NULL)
  c->place = strdup(place);
 if (c == NULL || c->place == NULL || r == NULL || !may || pipe(p) != 0)
 {
  walk_lose(w, may ? &w->unread : &w->left_out);
  if (c != NULL)
   free(c->place);
  free(c);
  free(r);
  return;
 }
 (void)fcntl(p[0], F_SETFD, FD_CLOEXEC);  /* it may be kept: no program run later holds it */
 (void)fcntl(p[0], F_SETFL, O_NONBLOCK);
 c->walk = w;
 c->last_link = &c->links;
 c->rd = p[0];
 c->sent = c->heard = walk_ms();
 c->pid = walk_fork(r, links ? NULL : place, p[1]);
 close(p[1]);
 free(r);
 c->next = w->children;
 w->children = c;
 if (c->pid < 0)
 {
  close(c->rd);
  walk_lose(w, &w->unread);
 }
 else if (w->serving)
  walk_watch(c);
}

/** walk_send_folder - Send a child through the folder @place, a mount of its own unless it is "". */
static void walk_send_folder(WpeWalk *w, const char *place, const WalkTrust *trust)
{
 WalkRoom *r = walk_room(w, w->may.folders, w->may.folders * WALK_PATH_ROOM + WPE_PATH_SIZE);

 if (r != NULL && trust != NULL)
  r->trust = *trust;
 walk_send(w, r, place, 0);
}

/** walk_room_for_links - The memory for the child that goes to the links of @c with
 * the trust of the first one: each of them has a place, so that a broken one costs
 * the list nothing. */
static WalkRoom *walk_room_for_links(const WpeWalk *w, const WalkChild *c)
{
 size_t places = 0, names = 0;
 const WalkLink *l;
 WalkRoom *r;

 for (l = c->links; l != NULL; l = l->next)
  if (memcmp(&l->trust, &c->links->trust, sizeof l->trust) == 0)
  {
   places++;
   names += strlen(l->path) + 1;
  }
 r = walk_room(w, places, names);
 if (r != NULL)
  r->trust = c->links->trust;
 return(r);
}

/** walk_send_links - Send a child to each mount the links handed back by @c lead into. */
static void walk_send_links(WpeWalk *w, WalkChild *c)
{
 WalkLink *l, **from;
 WalkRoom *r;
 size_t len;

 while (c->links != NULL && !w->cut)
 {
  r = walk_room_for_links(w, c);
  if (r == NULL)
  {
   walk_lose(w, &w->unread);
   return;
  }
  for (from = &c->links; *from != NULL;)
  {
   l = *from;
   if (memcmp(&l->trust, &r->trust, sizeof l->trust) != 0)
   {
    from = &l->next;
    continue;
   }
   len = strlen(l->path) + 1;
   memcpy(r->names + r->used, l->path, len);
   r->folder[r->nfolders++] = r->used;
   r->used += len;
   *from = l->next;
   free(l);
  }
  c->last_link = from;
  walk_send(w, r, r->names, 1);
 }
}

/** walk_keep_link - Keep a link handed back until its child is through. */
static void walk_keep_link(WalkChild *c, const char *path, const WalkTrust *trust)
{
 WalkLink *l = malloc(sizeof *l + strlen(path) + 1);

 if (l == NULL)
 {
  walk_lose(c->walk, &c->walk->unread);
  return;
 }
 l->next = NULL;
 l->trust = *trust;
 memcpy(l->path, path, strlen(path) + 1);
 *c->last_link = l;
 c->last_link = &l->next;
}

/** walk_child_gone - Nothing more comes from @c. */
static void walk_child_gone(WalkChild *c)
{
 walk_unwatch(c);
 close(c->rd);
 c->pid = -1;
}

/** walk_drop_children - End every child still at work.  One that may sleep in the kernel is remembered. */
static void walk_drop_children(WpeWalk *w)
{
 WalkChild *c;
 long now = walk_ms();

 for (c = w->children; c != NULL; c = c->next)
 {
  if (c->pid < 0)
   continue;
  walk_unwatch(c);
  if (now - c->heard >= WALK_ASLEEP_MS)
   wpe_far_leave_asleep(c->place, c->pid, c->rd, now - c->sent);
  else
  {
   wpe_far_end(c->pid);
   close(c->rd);
  }
  c->pid = -1;
 }
}

/** walk_child_moved - @c is through the folder it was in, and at @place now. */
static void walk_child_moved(WalkChild *c, const char *place)
{
 char *now;

 if (strcmp(c->place, place) == 0 || (now = strdup(place)) == NULL)
  return;                                 /* the folder it was sent to has not answered yet */
 wpe_far_heard(c->place);
 free(c->place);
 c->place = now;
}

/** walk_take - Act on one record of @c. */
static void walk_take(WalkChild *c, const WalkHead *h, const char *path)
{
 WpeWalk *w = c->walk;

 w->fresh |= (h->says != WALK_SAYS_BEAT && h->says != WALK_SAYS_AT);
 if (h->says == WALK_SAYS_FILE && w->nnames < w->may.files)
 {
  w->names[w->nnames] = strdup(path);
  w->nnames += (w->names[w->nnames] != NULL);
  w->sorted = 0;
 }
 else if (h->says == WALK_SAYS_FILE || h->says == WALK_SAYS_CUT)
  w->cut = 1;
 else if (h->says == WALK_SAYS_MOUNT)
  walk_send_folder(w, path, &h->trust);
 else if (h->says == WALK_SAYS_LINK)
  walk_keep_link(c, path, &h->trust);
 else if (h->says == WALK_SAYS_AT)
  walk_child_moved(c, path);
 else if (h->says == WALK_SAYS_SHUT)
  walk_lose(w, &w->left_out);
 else if (h->says == WALK_SAYS_CROWD)
  w->crowded = 1;
 else if (h->says == WALK_SAYS_LOST)
  walk_lose(w, &w->unread);
 else if (h->says == WALK_SAYS_END)
 {
  walk_child_gone(c);
  wpe_far_heard(c->place);
  walk_send_links(w, c);
 }
}

/** walk_take_all - Act on every whole record that came from @c. */
static void walk_take_all(WalkChild *c)
{
 char path[WPE_PATH_SIZE];
 WalkHead h;
 size_t at = 0;

 while (c->pid >= 0 && !c->walk->cut && c->have - at >= sizeof h)
 {
  memcpy(&h, c->said + at, sizeof h);
  if (c->have - at < sizeof h + h.len || h.len >= sizeof path)
   break;
  memcpy(path, c->said + at + sizeof h, h.len);
  path[h.len] = '\0';
  at += sizeof h + h.len;
  walk_take(c, &h, path);
 }
 memmove(c->said, c->said + at, c->have - at);
 c->have -= at;
}

/** walk_hear - Read what waits from @c, one piece.  Return: 0 when nothing waited. */
static int walk_hear(WalkChild *c)
{
 ssize_t got = read(c->rd, c->said + c->have, sizeof c->said - c->have);

 if (got < 0)
  return(0);
 if (got == 0)                            /* it ended before it was through */
 {
  walk_child_gone(c);
  walk_lose(c->walk, &c->walk->unread);
  walk_send_links(c->walk, c);
  return(0);
 }
 c->have += (size_t)got;
 c->heard = walk_ms();
 walk_take_all(c);
 if (c->walk->cut)
  walk_drop_children(c->walk);
 return(1);
}

/** walk_show - Tell whoever shows the list, when there is something to tell. */
static void walk_show(WpeWalk *w)
{
 int silent = wpe_walk_silent(w);

 if (!w->fresh && silent == w->was_silent)
  return;
 w->fresh = 0;
 w->was_silent = silent;
 if (w->changed != NULL)
  (*w->changed)(w->data);
}

/** walk_rest - No child is at work any more: nothing is watched. */
static void walk_rest(WpeWalk *w)
{
 if (w->serving && w->timer > 0)
  wpe_timer_del(w->timer);
 w->timer = 0;
 w->serving = 0;
}

/** walk_readable - wpe_fd_add: names came from a child. */
static void walk_readable(int fd, void *data)
{
 WalkChild *c = data;
 WpeWalk *w = c->walk;

 (void)fd;
 (void)walk_hear(c);
 if (!wpe_walk_over(w))
  return;                                 /* the tick shows it */
 walk_rest(w);
 walk_show(w);
}

/** walk_hear_unwatched - Take what waits from the children the loop does not read. */
static void walk_hear_unwatched(WpeWalk *w)
{
 WalkChild *c;
 int i;

 for (c = w->children; c != NULL; c = c->next)
  for (i = 0; i < WALK_PIECES && c->pid >= 0 && !c->watched; i++)
   if (!walk_hear(c))
    break;
}

/** walk_tick - wpe_timer_add: show what came, and let the links of a silent child go without it. */
static void walk_tick(void *data)
{
 WpeWalk *w = data;
 WalkChild *c;

 walk_hear_unwatched(w);
 for (c = w->children; c != NULL; c = c->next)
  if (c->pid >= 0 && walk_ms() - c->heard >= WPE_FAR_ANSWER_MS)
   walk_send_links(w, c);
 if (wpe_walk_over(w))
  walk_rest(w);
 walk_show(w);
}

WpeWalk *wpe_walk_start(const WpeWalkBounds *bounds)
{
 WpeWalk *w = calloc(1, sizeof *w);

 if (w == NULL)
  return(NULL);
 w->may = *bounds;
 w->names = calloc(bounds->files + 1, sizeof *w->names);
 if (w->names == NULL)
 {
  free(w);
  return(NULL);
 }
 walk_send_folder(w, "", NULL);
 return(w);
}

int wpe_walk_settle(WpeWalk *w, int ms)
{
 struct pollfd fds[WPE_FAR_ASK_MAX];
 WalkChild *who[WPE_FAR_ASK_MAX], *c;
 long end = walk_ms() + ms, left;
 int i, n;

 while (!wpe_walk_over(w) && (left = end - walk_ms()) > 0)
 {
  n = 0;
  for (c = w->children; c != NULL && n < WPE_FAR_ASK_MAX; c = c->next)
   if (c->pid >= 0)
   {
    who[n] = c;
    fds[n].fd = c->rd;
    fds[n].events = POLLIN;
    fds[n++].revents = 0;
   }
  if (poll(fds, (nfds_t)n, (int)left) <= 0)
   continue;
  for (i = 0; i < n; i++)
   if (fds[i].revents != 0 && who[i]->pid >= 0)
    (void)walk_hear(who[i]);
 }
 if (wpe_walk_over(w))
  walk_rest(w);
 return(wpe_walk_over(w));
}

void wpe_walk_serve(WpeWalk *w, void (*changed)(void *data), void *data)
{
 WalkChild *c;

 if (wpe_walk_over(w))
  return;
 w->changed = changed;
 w->data = data;
 w->fresh = 0;
 w->was_silent = wpe_walk_silent(w);
 for (c = w->children; c != NULL; c = c->next)
  if (c->pid >= 0)
   walk_watch(c);
 w->serving = 1;
 w->timer = wpe_timer_add(WALK_TICK_MS, 1, walk_tick, w);
}

void wpe_walk_stop(WpeWalk *w)
{
 w->changed = NULL;
 walk_drop_children(w);
 walk_rest(w);
}

void wpe_walk_free(WpeWalk *w)
{
 WalkChild *c;
 WalkLink *l;
 size_t i;

 if (w == NULL)
  return;
 wpe_walk_stop(w);
 while ((c = w->children) != NULL)
 {
  w->children = c->next;
  while ((l = c->links) != NULL)
  {
   c->links = l->next;
   free(l);
  }
  free(c->place);
  free(c);
 }
 for (i = 0; i < w->nnames; i++)
  free(w->names[i]);
 free(w->names);
 free(w);
}

/** walk_name_cmp - Order paths shallow first, then by name. */
static int walk_name_cmp(const void *a, const void *b)
{
 const char *x = *(char *const *)a, *y = *(char *const *)b;
 int dx = walk_depth(x), dy = walk_depth(y);

 if (dx != dy)
  return(dx < dy ? -1 : 1);
 return(strcmp(x, y));
}

char *const *wpe_walk_names(WpeWalk *w, size_t *n)
{
 if (!w->sorted)
  qsort(w->names, w->nnames, sizeof *w->names, walk_name_cmp);
 w->sorted = 1;
 *n = w->nnames;
 return(w->names);
}

int wpe_walk_over(const WpeWalk *w)
{
 const WalkChild *c;

 for (c = w->children; c != NULL; c = c->next)
  if (c->pid >= 0)
   return(0);
 return(1);
}

int wpe_walk_cut(const WpeWalk *w)
{
 return(w->cut || w->crowded);
}

int wpe_walk_silent(const WpeWalk *w)
{
 const WalkChild *c;
 long now = walk_ms();

 for (c = w->children; c != NULL; c = c->next)
  if (c->pid >= 0 && now - c->heard >= WPE_FAR_ANSWER_MS)
   return(1);
 return(0);
}

int wpe_walk_left_out(const WpeWalk *w)
{
 return(w->left_out);
}

int wpe_walk_unread(const WpeWalk *w)
{
 return(w->unread);
}
