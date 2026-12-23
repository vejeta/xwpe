/* we_contain_hold.c -- see we_contain_hold.h. */
#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <poll.h>

#include "we_contain_hold.h"
#include "we_fdloop.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_pin.h"
#include "we_platform.h"
#include "we_seen.h"
#include "we_testseam.h"

#if WPE_HAS_INOTIFY && WPE_PIN_AVAILABLE
#define HOLD_AVAILABLE 1
#else
#define HOLD_AVAILABLE 0
#endif

/* What the sentence says when no watch could be had. */
#define HOLD_WHY_NO_INSTANCE "the editor has no inotify instance (fs.inotify.max_user_instances is used up)"
#define HOLD_WHY_NO_WATCH    "a folder on the way to %s cannot be watched (fs.inotify.max_user_watches)"
#define HOLD_WHY_NOT_LINUX   "this system has no way to watch the folders of an overlay"
#define HOLD_WHY_LINK        "a link or another folder stands on the way to %s"
#define HOLD_WHY_UNREADABLE  "a folder on the way to %s cannot be read, so it cannot be watched"
#define HOLD_WHY_OTHER       "a folder on the way to %s cannot be watched (%s)"

/* The most holds at once (a start holds only from its plan to its first process's word) and the
   most watches one hold has: the way to a lower folder is a few dozen names. */
#define HOLD_MAX        WPE_HOLD_TEST_SLOTS
#define HOLD_WATCH_MAX  512

#if HOLD_AVAILABLE

/* One watched folder of a hold: its watch, the name on the way in it ("" for the lower folder), and
   the lower folder the way belongs to. */
typedef struct {
 int  wd;
 char next[WPE_NAME_SIZE];
 int  lower;
} HoldWatch;

/* The identity of one folder of the way as it was pinned, to compare when events were lost (the owner of
   what a look found is we_seen.c). */
typedef WpeSeenIdent HoldIdent;

typedef struct {
 int         active;
 unsigned long gen;                     /* which start holds the slot: a handle of an older one is stale */
 int         aborted;
 int         overflowed;                /* the queue lost events: the way is looked at again, not taken as replaced */
 size_t      nident;
 HoldIdent  *ident;                     /* every folder of every way, in walk order */
 int         whose;                     /* the number of the lower whose way changed */
 size_t      nlowers;
 char      **lowers;                    /* owned copies */
 size_t      nwatch;
 HoldWatch  *watch;
} HoldState;

/* What a caller holds: the slot and the generation it was made in.  A slot taken over by a newer
   start has another generation, so the older start's handle never reads the newer one's answer. */
struct WpeContainHold {
 int           slot;
 unsigned long gen;
};

static unsigned long hold_gen;
static HoldState hold_slots[HOLD_MAX];
static int hold_fd = -1;                /* the one instance, made on the first hold */

/* The events the way of a folder cares about: a name made, removed or moved in a folder of the way,
   and the folder itself moved, removed or unmounted. */
#define HOLD_MASK_WAY   (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | \
                         IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT)
#define HOLD_MASK_NAMES (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)
#define HOLD_MASK_SELF  (IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT | IN_IGNORED | IN_Q_OVERFLOW)

int wpe_hold_event_aborts(uint32_t mask, const char *name, const char *next)
{
 if (mask & HOLD_MASK_SELF)
  return 1;
 if ((mask & HOLD_MASK_NAMES) && name && next && next[0] && strcmp(name, next) == 0)
  return 1;
 return 0;
}

static void hold_drain(void);

/** hold_on_readable - The loop says events are queued: read them now, so a busy folder cannot fill the queue. */
static void hold_on_readable(int fd, void *data)
{
 (void)fd;
 (void)data;
 hold_drain();
}

/**
 * hold_instance - The editor's one inotify instance.  Return: its descriptor, or -1.
 *
 * What the user gets: a start is held while the editor goes on, and a folder that changes all the time
 * (a temporary folder) must not fill the queue and end the start for lost events; the instance is on
 * the editor's loop, which reads what comes as it comes.
 */
static int hold_instance(void)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_WATCH_NONE) != 0)
  return -1;
 if (hold_fd < 0) {
  hold_fd = inotify_init1(IN_CLOEXEC);
  if (hold_fd >= 0 && fcntl(hold_fd, F_SETFL, fcntl(hold_fd, F_GETFL) | O_NONBLOCK) != 0) {
   close(hold_fd);               /* a queue that could wait would hold the editor */
   hold_fd = -1;
  }
  if (hold_fd >= 0 && wpe_fd_add(hold_fd, POLLIN, hold_on_readable, NULL) < 0) {
   close(hold_fd);
   hold_fd = -1;
  }
 }
 return hold_fd;
}

/** hold_is_watched - Does an active hold other than @but still watch @wd? */
static int hold_is_watched(int wd, const HoldState *but)
{
 size_t i, k;

 for (i = 0; i < HOLD_MAX; i++) {
  if (!hold_slots[i].active || &hold_slots[i] == but)
   continue;
  for (k = 0; k < hold_slots[i].nwatch; k++)
   if (hold_slots[i].watch[k].wd == wd)
    return 1;
 }
 return 0;
}

/** hold_free_slot - Let go of what a slot holds: its watches (those no other hold uses), its names. */
static void hold_free_slot(HoldState *h)
{
 size_t i;

 for (i = 0; i < h->nwatch; i++)
  if (hold_fd >= 0 && !hold_is_watched(h->watch[i].wd, h))
   inotify_rm_watch(hold_fd, h->watch[i].wd);
 for (i = 0; i < h->nlowers; i++)
  free(h->lowers[i]);
 free(h->lowers);
 free(h->watch);
 free(h->ident);
 memset(h, 0, sizeof *h);
}

/** hold_take_slot - A free slot; when none is, the oldest start's, which then answers ABORT. */
static HoldState *hold_take_slot(void)
{
 size_t i, oldest = 0;

 for (i = 0; i < HOLD_MAX; i++)
  if (!hold_slots[i].active)
   return &hold_slots[i];
 for (i = 1; i < HOLD_MAX; i++)
  if (hold_slots[i].gen < hold_slots[oldest].gen)
   oldest = i;
 hold_free_slot(&hold_slots[oldest]);
 return &hold_slots[oldest];
}

static int hold_last_errno;             /* why the last watch could not be added */

/** hold_add_watch - Watch the folder behind @fd with @mask and record it in @h.  Return: 0 or -1. */
static int hold_add_watch(HoldState *h, int fd, uint32_t mask, const char *next, int lower)
{
 char link[64];
 HoldWatch *w;
 int wd;

 if (h->nwatch >= HOLD_WATCH_MAX) {
  hold_last_errno = ENOSPC;
  return -1;
 }
 if (WPE_FMT_WHOLE(link, "/proc/self/fd/%d", fd) != WPE_FMT_OK)
  return -1;
 wd = inotify_add_watch(hold_fd, link, mask | IN_MASK_ADD | IN_ONLYDIR);
 if (wd < 0) {
  hold_last_errno = errno;
  return -1;
 }
 w = &h->watch[h->nwatch];
 w->wd = wd;
 w->lower = lower;
 WPE_FMT_SHOWN(w->next, "%s", next);
 h->nwatch++;
 return 0;
}

/** hold_note_ident - Keep the identity of the folder behind @fd as the next one of the way.  Return: 0 or -1. */
static int hold_note_ident(HoldState *h, int fd)
{
 WpeSeen seen;

 if (h->nident >= HOLD_WATCH_MAX || wpe_seen_look_fd(fd, &seen) != 0) {
  hold_last_errno = ENOSPC;
  return -1;
 }
 wpe_seen_ident_of_seen(&seen, &h->ident[h->nident]);
 h->nident++;
 return 0;
}

/**
 * hold_folder_needs_watch - Could a program of this user change what is in the folder behind @fd?
 * @fd: a pinned descriptor of the folder.
 *
 * Only the system's folders (root's, that no one else can write) are left unwatched: a name on the
 * way there cannot be swapped by a program of the user.  A folder of the user is watched whatever its
 * mode today, because its owner can change the mode (a 0555 folder is one chmod from writable).  The
 * folder itself is the lower one when it is the last of the way: a change to it is a change of its
 * parent's name for it, so it needs no watch of its own.
 */
static int hold_folder_needs_watch(int fd)
{
 return wpe_pin_folder_is_the_users(fd);
}

static void (*hold_after_watches)(void);   /* the test seam of wpe_hold_test_after_watches */

/** wpe_hold_test_after_watches - A test's function run when a hold's watches have just been added (NULL: none). */
void wpe_hold_test_after_watches(void (*fn)(void))
{
 hold_after_watches = fn;
}

/**
 * hold_say_why - The words of a way that could not be watched, by what the system answered.
 * @why, @whysz: the room; @rc: 1 for a link or another folder on the way, -1 for a watch that failed;
 * @lower: the lower folder.
 *
 * What the user gets: a folder that cannot be read is said to be unreadable, and only an exhausted
 * watch table is blamed on the system's limit.
 */
static void hold_say_why(char *why, size_t whysz, int rc, const char *lower)
{
 if (rc > 0)
  (void)wpe_fmt_shown(why, whysz, HOLD_WHY_LINK, lower);
 else if (hold_last_errno == ENOSPC)
  (void)wpe_fmt_shown(why, whysz, HOLD_WHY_NO_WATCH, lower);
 else if (hold_last_errno == EACCES)
  (void)wpe_fmt_shown(why, whysz, HOLD_WHY_UNREADABLE, lower);
 else
  (void)wpe_fmt_shown(why, whysz, HOLD_WHY_OTHER, lower, strerror(hold_last_errno));
}

/**
 * hold_watch_way - Watch each folder from the root to @lower, through a pinned descriptor.
 * @h: the hold; @lower: the lower folder; @which: its number.
 * Return: 0, 1 for a link or another folder on the way (no pin), -1 when a watch could not be added.
 */
static int hold_watch_way(HoldState *h, const char *lower, int which)
{
 char prefix[WPE_PATH_SIZE] = "";
 const char *at = lower;
 size_t len, plen = 0;

 for (;;) {
  const char *slash;
  char next[WPE_NAME_SIZE];
  int fd, last, rc;

  while (*at == '/')
   at++;
  slash = strchr(at, '/');
  len = slash ? (size_t)(slash - at) : strlen(at);
  last = (len == 0);
  if (len >= sizeof next)
   return 1;
  memcpy(next, at, len);
  next[len] = '\0';
  fd = wpe_pin_open(prefix[0] ? prefix : "/");
  if (fd < 0)
   return 1;
  rc = hold_note_ident(h, fd);
  if (rc == 0 && !last && hold_folder_needs_watch(fd))
   rc = hold_add_watch(h, fd, HOLD_MASK_WAY, next, which);
  close(fd);
  if (rc != 0)
   return -1;
  if (last)
   return 0;
  if (plen + 1 + len >= sizeof prefix)
   return 1;
  memcpy(prefix + plen, "/", 1);
  memcpy(prefix + plen + 1, next, len + 1);
  plen += 1 + len;
  at += len;
 }
}

WpeContainHold *wpe_hold_open(const char *const *lowers, size_t n, char *why, size_t whysz)
{
 HoldState *h;
 WpeContainHold *handle;
 size_t i;
 int rc = 0;

 if (why && whysz)
  why[0] = '\0';
 if (hold_instance() < 0) {
  if (why && whysz)
   wpe_fmt_shown(why, whysz, "%s", HOLD_WHY_NO_INSTANCE);
  return NULL;
 }
 hold_drain();                         /* what is queued came before this hold: it is nobody's to judge */
 h = hold_take_slot();
 if (h->active)
  hold_free_slot(h);
 memset(h, 0, sizeof *h);
 h->watch = calloc(HOLD_WATCH_MAX, sizeof *h->watch);
 h->ident = calloc(HOLD_WATCH_MAX, sizeof *h->ident);
 h->lowers = calloc(n ? n : 1, sizeof *h->lowers);
 if (!h->watch || !h->ident || !h->lowers) {
  hold_free_slot(h);
  return NULL;
 }
 h->active = 1;
 h->whose = -1;
 h->gen = ++hold_gen;
 for (i = 0; i < n && rc == 0; i++) {
  h->lowers[i] = strdup(lowers[i]);
  if (!h->lowers[i]) {
   rc = -1;
   break;
  }
  h->nlowers = i + 1;
  hold_last_errno = 0;
  rc = hold_watch_way(h, lowers[i], (int)i);
  if (rc != 0 && why && whysz)
   hold_say_why(why, whysz, rc, lowers[i]);
 }
 if (rc == 0) {
  if (hold_after_watches)
   hold_after_watches();               /* a test's swap at the moment the watches have just come to stand */
  handle = malloc(sizeof *handle);
  if (handle) {
   handle->slot = (int)(h - hold_slots);
   handle->gen = h->gen;
   return handle;
  }
 }
 hold_free_slot(h);
 return NULL;
}

/** hold_state_of - The state a handle stands for, or NULL when its start was let go or taken over. */
static HoldState *hold_state_of(const WpeContainHold *handle)
{
 HoldState *h;

 if (!handle || handle->slot < 0 || handle->slot >= HOLD_MAX)
  return NULL;
 h = &hold_slots[handle->slot];
 if (!h->active || h->gen != handle->gen)
  return NULL;
 return h;
}

/**
 * hold_ident_changed - Walk the ways again and compare each folder with the one pinned.
 * @h: the hold.
 * Return: the number of the first lower folder whose way is no longer the pinned one, or -1 when
 * every folder of every way is still the pinned one.
 *
 * What the user gets: events lost in a busy folder do not turn into "replaced": the editor looks, and
 * names a folder only when it really changed.
 */
static int hold_ident_changed(const HoldState *h)
{
 size_t k = 0, w;

 for (w = 0; w < h->nlowers; w++) {
  char prefix[WPE_PATH_SIZE] = "";
  const char *at = h->lowers[w];
  size_t plen = 0;

  for (;;) {
   const char *slash;
   WpeSeen seen;
   WpeSeenIdent now;
   size_t len;
   int fd, ok, last;

   while (*at == '/')
    at++;
   slash = strchr(at, '/');
   len = slash ? (size_t)(slash - at) : strlen(at);
   last = (len == 0);
   fd = wpe_pin_open(prefix[0] ? prefix : "/");
   ok = fd >= 0 && wpe_seen_look_fd(fd, &seen) == 0 && k < h->nident;
   if (ok) {
    wpe_seen_ident_of_seen(&seen, &now);
    ok = wpe_seen_ident_same(&h->ident[k], &now);
   }
   if (fd >= 0)
    close(fd);
   if (!ok)
    return (int)w;
   k++;
   if (last)
    break;
   if (plen + 1 + len >= sizeof prefix)
    return (int)w;
   memcpy(prefix + plen, "/", 1);
   memcpy(prefix + plen + 1, at, len);
   prefix[plen + 1 + len] = '\0';
   plen += 1 + len;
   at += len;
  }
 }
 return -1;
}

/** hold_apply - Let one event decide for every hold that watches its folder. */
static void hold_apply(const struct inotify_event *ev)
{
 size_t i, k;

 for (i = 0; i < HOLD_MAX; i++) {
  HoldState *h = &hold_slots[i];

  if (!h->active)
   continue;
  if (ev->mask & IN_Q_OVERFLOW) {      /* events were lost: the way is looked at again when the answer is asked */
   h->overflowed = 1;
   continue;
  }
  for (k = 0; k < h->nwatch; k++) {
   if (h->watch[k].wd != ev->wd)
    continue;
   if (wpe_hold_event_aborts(ev->mask, ev->len ? ev->name : NULL, h->watch[k].next) && !h->aborted) {
    h->aborted = 1;
    h->whose = h->watch[k].lower;
   }
  }
 }
}

/** hold_drain - Read everything the instance has queued, and let each event decide. */
static void hold_drain(void)
{
 char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));

 for (;;) {
  ssize_t got = read(hold_fd, buf, sizeof buf);
  char *p;

  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0)
   return;
  for (p = buf; p < buf + got; ) {
   const struct inotify_event *ev = (const struct inotify_event *)p;

   hold_apply(ev);
   p += sizeof *ev + ev->len;
  }
 }
}

int wpe_hold_check(WpeContainHold *handle, char *place, size_t n)
{
 HoldState *h = hold_state_of(handle);

 if (place && n)
  place[0] = '\0';
 if (!h)
  return 0;                            /* a hold that was let go (or taken over by a newer start) is never GO */
 if (hold_fd >= 0)
  hold_drain();
 if (wpe_test_fault_count(WPE_TEST_FAULT_CONTAIN_WATCH_OVERFLOW) != 0)
  h->overflowed = 1;
 if (h->overflowed && !h->aborted) {
  int changed = hold_ident_changed(h);

  h->aborted = 1;                      /* events were lost: never GO on them, whatever the look finds */
  h->whose = changed;                  /* -1: every folder is the pinned one, only the events are gone */
 }
 if (h->aborted && place && n && h->whose >= 0 && (size_t)h->whose < h->nlowers)
  wpe_fmt_shown(place, n, "%s", h->lowers[h->whose]);
 return !h->aborted;
}

void wpe_hold_close(WpeContainHold *handle)
{
 HoldState *h = hold_state_of(handle);

 if (h)
  hold_free_slot(h);
 free(handle);
}

#else /* no way to watch */

int wpe_hold_event_aborts(uint32_t mask, const char *name, const char *next)
{
 (void)mask; (void)name; (void)next;
 return 1;
}

WpeContainHold *wpe_hold_open(const char *const *lowers, size_t n, char *why, size_t whysz)
{
 (void)lowers; (void)n;
 if (why && whysz)
  wpe_fmt_shown(why, whysz, "%s", HOLD_WHY_NOT_LINUX);
 return NULL;
}

void wpe_hold_test_after_watches(void (*fn)(void))
{
 (void)fn;
}

int wpe_hold_check(WpeContainHold *h, char *place, size_t n)
{
 (void)h;
 if (place && n)
  place[0] = '\0';
 return 0;
}

void wpe_hold_close(WpeContainHold *h)
{
 (void)h;
}

#endif
