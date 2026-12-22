/* we_contain_hold.c -- see we_contain_hold.h. */
#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

#include "we_contain_hold.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_pin.h"
#include "we_testseam.h"

#if defined(__linux__) && WPE_PIN_AVAILABLE
#define HOLD_AVAILABLE 1
#include <sys/inotify.h>
#else
#define HOLD_AVAILABLE 0
#endif

/* What the sentence says when no watch could be had. */
#define HOLD_WHY_NO_INSTANCE "the editor has no inotify instance (fs.inotify.max_user_instances is used up)"
#define HOLD_WHY_NO_WATCH    "a folder on the way to %s cannot be watched (fs.inotify.max_user_watches)"
#define HOLD_WHY_NOT_LINUX   "this system has no way to watch the folders of an overlay"
#define HOLD_WHY_LINK        "a link or another folder stands on the way to %s"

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

typedef struct {
 int         active;
 unsigned long gen;                     /* which start holds the slot: a handle of an older one is stale */
 int         aborted;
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

/** hold_instance - The editor's one inotify instance.  Return: its descriptor, or -1. */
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
 memset(h, 0, sizeof *h);
}

/** hold_take_slot - A free slot; when none is, the oldest start's, which then answers ABORT. */
static HoldState *hold_take_slot(void)
{
 size_t i;

 for (i = 0; i < HOLD_MAX; i++)
  if (!hold_slots[i].active)
   return &hold_slots[i];
 hold_free_slot(&hold_slots[0]);
 return &hold_slots[0];
}

/** hold_add_watch - Watch the folder behind @fd with @mask and record it in @h.  Return: 0 or -1. */
static int hold_add_watch(HoldState *h, int fd, uint32_t mask, const char *next, int lower)
{
 char link[64];
 int wd;

 if (h->nwatch >= HOLD_WATCH_MAX)
  return -1;
 if (WPE_FMT_WHOLE(link, "/proc/self/fd/%d", fd) != WPE_FMT_OK)
  return -1;
 wd = inotify_add_watch(hold_fd, link, mask | IN_MASK_ADD | IN_ONLYDIR);
 if (wd < 0)
  return -1;
 h->watch[h->nwatch].wd = wd;
 h->watch[h->nwatch].lower = lower;
 (void)wpe_fmt_shown(h->watch[h->nwatch].next, sizeof h->watch[h->nwatch].next, "%s", next);
 h->nwatch++;
 return 0;
}

/**
 * hold_user_can_write - Could a program of this user change what is in the folder behind @fd?
 * @fd: a pinned descriptor of the folder.
 *
 * A folder the user cannot write cannot have a name on the way swapped by a program of the user, so
 * it is not watched (and the watch, which needs read permission, could not always be made there: a
 * home that is searchable and not readable).  The folder itself is the lower one when it is the last
 * of the way: a change to it is a change of its parent's name for it, so it needs no watch of its own.
 */
static int hold_user_can_write(int fd)
{
 char link[64];

 if (WPE_FMT_WHOLE(link, "/proc/self/fd/%d", fd) != WPE_FMT_OK)
  return 1;                            /* cannot tell: watch it */
 return faccessat(AT_FDCWD, link, W_OK, AT_EACCESS) == 0;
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
  rc = 0;
  if (!last && hold_user_can_write(fd))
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
 h = hold_take_slot();
 if (h->active)
  hold_free_slot(h);
 memset(h, 0, sizeof *h);
 h->watch = calloc(HOLD_WATCH_MAX, sizeof *h->watch);
 h->lowers = calloc(n ? n : 1, sizeof *h->lowers);
 if (!h->watch || !h->lowers) {
  hold_free_slot(h);
  return NULL;
 }
 h->active = 1;
 h->gen = ++hold_gen;
 for (i = 0; i < n && rc == 0; i++) {
  h->lowers[i] = strdup(lowers[i]);
  if (!h->lowers[i]) {
   rc = -1;
   break;
  }
  h->nlowers = i + 1;
  rc = hold_watch_way(h, lowers[i], (int)i);
  if (rc != 0 && why && whysz)
   wpe_fmt_shown(why, whysz, rc > 0 ? HOLD_WHY_LINK : HOLD_WHY_NO_WATCH, lowers[i]);
 }
 if (rc == 0) {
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

/** hold_apply - Let one event decide for every hold that watches its folder. */
static void hold_apply(const struct inotify_event *ev)
{
 size_t i, k;

 for (i = 0; i < HOLD_MAX; i++) {
  HoldState *h = &hold_slots[i];

  if (!h->active)
   continue;
  if (ev->mask & IN_Q_OVERFLOW) {      /* events were lost: nothing can be said of any way */
   h->aborted = 1;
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
  h->aborted = 1;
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
