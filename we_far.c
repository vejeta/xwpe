/* we_far.c -- see we_far.h.
 *
 * Between the fork and its _exit the child makes only calls that take no lock
 * and allocate nothing, since the graphical editor has library threads
 * (tests/check-child-exec.sh reads the compiled path).  It holds no terminal
 * and no display, and a folder of its own that blocks no unmount.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

#include "we_child.h"
#include "we_far.h"
#include "we_path.h"
#include "we_seen.h"
#include "we_testseam.h"

/** One question on its way: the folder, the child that asks and where its byte comes. */
typedef struct {
 char *path;                     /* owned copy; NULL: no child to wait for */
 pid_t pid;
 int rd;
 long sent;                      /* when the child was sent, by far_clock_ms */
 long unheard;                   /* when a wait long enough to judge the folder ended without a byte; 0: none did */
 long mount;                     /* the mount it was left waiting on (wpe_seen_mount_number); 0: not told */
} far_ask_t;

/* The children that did not answer in time.  Such a child is no proof about its
   folder, so the next question sends another, FAR_LOOK_MAX of them at most; past
   that the newest is waited for.  A request of the user's still sends one more
   when the newest is FAR_AGAIN_MS old, up to FAR_ASKED_MAX for the folder: the
   folder may be mounted anew or answer again, and the old children never hear it.
   A child that ends gives its place back. */
#define FAR_STUCK_MAX   64
#define FAR_LOOK_MAX    3
#define FAR_ASKED_MAX   16
#define FAR_AGAIN_MS    10000L
/* The editor's own looks.  A folder that takes longer than FAR_FIRST_MS may be one
   of several dead mounts, so the mounts beside it are asked inside the same wait;
   one that stayed silent through a wait that ended less than FAR_JUST_MS ago is
   waited for FAR_KNOWN_MS only. */
#define FAR_FIRST_MS    100
#define FAR_JUST_MS     4000L
#define FAR_KNOWN_MS    60
static far_ask_t far_stuck[FAR_STUCK_MAX];

/** What sends the signal to a child that did not answer. */
static int (*far_send)(pid_t pid, int sig) = kill;

/** What tells that a wait has to be given up (wpe_far_set_end). */
static int (*far_end_fd)(void);

void wpe_far_set_end(int (*fd)(void))
{
 far_end_fd = fd;
}

void wpe_far_kill_set(int (*send)(pid_t pid, int sig))
{
 far_send = (send != NULL ? send : kill);
}

/**
 * wpe_far_child - In the child: ask the file system of @path, then say one byte.
 * @path: the folder; @wr: where the byte goes.
 *
 * Entered with every signal held: the editor's handlers are taken away first,
 * so none of them runs in here.
 */
static __attribute__((noinline)) void wpe_far_child(const char *path, int wr)
{
 struct statvfs v;
 sigset_t none;
 int sig;

 for (sig = 1; sig < NSIG; sig++)
  (void)signal(sig, SIG_DFL);
 sigemptyset(&none);
 sigprocmask(SIG_SETMASK, &none, NULL);
 if (dup2(wr, 0) < 0)
  _exit(1);
 wpe_child_close_from(1);
 if (path[0] == '/' && chdir("/") != 0)
  _exit(1);
 (void)statvfs(path, &v);                  /* the call that may never return */
 if (write(0, "a", 1) != 1)
  _exit(1);
 _exit(0);
}

/** far_clock_ms - The monotonic clock in milliseconds. */
static long far_clock_ms(void)
{
 struct timespec t;

 clock_gettime(CLOCK_MONOTONIC, &t);
 return(t.tv_sec * 1000L + t.tv_nsec / 1000000L);
}

/** far_fork - Fork the child that asks about @path, its byte coming on @wr.  Return: its number, or -1. */
static pid_t far_fork(const char *path, int wr)
{
 sigset_t all, held;
 pid_t pid;

 sigfillset(&all);
 pthread_sigmask(SIG_BLOCK, &all, &held);
 pid = fork();
 if (pid == 0)
  wpe_far_child(path, wr);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 return(pid);
}

void wpe_far_end(pid_t pid)
{
 sigset_t saved;

 WpeChildSignalBlock(&saved);
 if (waitpid(pid, NULL, WNOHANG) == 0)
  (void)(*far_send)(pid, SIGKILL);         /* never waited for: it may sleep until the mount lets go */
 WpeChildSignalRestore(&saved);
}

/** far_is_over - Has the child of @a said its byte or gone, without waiting? */
static int far_is_over(const far_ask_t *a)
{
 struct pollfd w;

 w.fd = a->rd;
 w.events = POLLIN;
 return(poll(&w, 1, 0) > 0);
}

/** far_forget - Give back the pipe and the name of a question that is over. */
static void far_forget(far_ask_t *a)
{
 close(a->rd);
 free(a->path);
 a->path = NULL;
}

/** far_drop_of_old_mounts - Forget the children left on @path when another mount
 * stands there now: they say nothing about it.
 *
 * What the user gets: a folder mounted anew is found by the next walk, however
 * often the dead one was asked.  The table of mounts is read only for a folder
 * where a child was left.
 */
static void far_drop_of_old_mounts(const char *path)
{
 long now = -1;
 int i;

 for (i = 0; i < FAR_STUCK_MAX; i++)
 {
  if (far_stuck[i].path == NULL || far_stuck[i].mount == 0 || strcmp(far_stuck[i].path, path) != 0)
   continue;
  if (now < 0)
   now = wpe_seen_mount_number(path);
  if (now != 0 && far_stuck[i].mount != now)
   far_forget(&far_stuck[i]);
 }
}

/** far_held - The children still waiting on @path, after those that ended gave
 * their places back, and those sent to a mount no longer there.  @newest gets the
 * last one sent (-1: none), @used the places taken by all folders. */
static int far_held(const char *path, int *newest, int *used)
{
 int i, held = 0;

 far_drop_of_old_mounts(path);
 *newest = -1;
 *used = 0;
 for (i = 0; i < FAR_STUCK_MAX; i++)
 {
  if (far_stuck[i].path == NULL)
   continue;
  if (far_is_over(&far_stuck[i]))
  {
   far_forget(&far_stuck[i]);              /* it woke: what it found is old */
   continue;
  }
  (*used)++;
  if (strcmp(far_stuck[i].path, path) != 0)
   continue;
  held++;
  if (*newest < 0 || far_stuck[i].sent > far_stuck[*newest].sent)
   *newest = i;
 }
 return(held);
}

/**
 * far_key - The one spelling @path is remembered by, without looking at it.
 * @path: a folder; @key: room for the spelling, WPE_PATH_SIZE bytes.
 *
 * What the user gets: "sub", "./sub/" and the whole name are one folder, so what
 * one walk learned about it the next one knows.
 * Return: @key, or @path when the whole name cannot be told.
 */
static const char *far_key(const char *path, char *key)
{
 const char *name = path;
 char here[WPE_PATH_SIZE];
 size_t len;

 while (name[0] == '.' && name[1] == '/')
  name += 2;
 if (name[0] == '/')
 {
  if (wpe_path_copy(key, WPE_PATH_SIZE, name))
   return(path);
 }
 else if (getcwd(here, sizeof here) == NULL ||
          (strcmp(name, ".") == 0 || name[0] == '\0' ? wpe_path_copy(key, WPE_PATH_SIZE, here)
                                                     : wpe_path_join(key, WPE_PATH_SIZE, here, name)))
  return(path);
 for (len = strlen(key); len > 1 && key[len - 1] == '/'; len--)
  key[len - 1] = '\0';
 return(key);
}

/** far_is_spent - Is a folder with @held children, @used places being taken in
 * all, past sending even a request of the user's? */
static int far_is_spent(int held, int used)
{
 if (held >= FAR_ASKED_MAX)
  return(1);
 return(held >= FAR_LOOK_MAX && used >= FAR_STUCK_MAX);   /* no place to remember one more */
}

/** far_again_ms - How old the newest child is before the user's request sends one more. */
static long far_again_ms(void)
{
 int shortened = wpe_test_fault_count(WPE_TEST_FAULT_FAR_AGAIN);

 if (shortened > 0)
  return(shortened);
 return(FAR_AGAIN_MS);
}

/** far_may_have - May a folder with @held children, the last one sent at place
 * @newest, @used places being taken in all, get one more?  @asked: the user asked for this. */
static int far_may_have(int held, int newest, int used, int asked)
{
 if (held < FAR_LOOK_MAX)
  return(1);
 return(asked && !far_is_spent(held, used) && far_clock_ms() - far_stuck[newest].sent >= far_again_ms());
}

/** far_take_stuck - When no child is to be sent for @path, move the newest one
 * that waits there into @a to be waited for again.  @asked: the user asked for
 * this.  Return: 1 when it did, 0 to send one. */
static int far_take_stuck(const char *key, int asked, far_ask_t *a)
{
 const char *path = key;
 int newest, used;
 int held = far_held(path, &newest, &used);

 if (far_may_have(held, newest, used, asked))
  return(0);
 *a = far_stuck[newest];
 far_stuck[newest].path = NULL;
 return(1);
}

int wpe_far_asks_no_more(const char *path)
{
 char key[WPE_PATH_SIZE];
 int newest, used;
 int held = far_held(far_key(path, key), &newest, &used);

 return(far_is_spent(held, used));
}

/** far_ask_begin - Have a child asking about @path, for a request of the user's
 * when @asked.  Return: 0 when nobody could be sent. */
static int far_ask_begin(const char *path, int asked, far_ask_t *a)
{
 char key[WPE_PATH_SIZE];
 int p[2];

 path = far_key(path, key);
 if (far_take_stuck(path, asked, a))
  return(1);
 if (pipe(p) != 0)
  return(0);
 (void)fcntl(p[0], F_SETFD, FD_CLOEXEC);   /* it may be kept: no program run later holds it */
 a->path = strdup(path);
 a->pid = (a->path != NULL ? far_fork(path, p[1]) : -1);
 a->rd = p[0];
 a->sent = far_clock_ms();
 a->unheard = 0;
 a->mount = 0;
 close(p[1]);
 if (a->pid >= 0)
  return(1);
 far_forget(a);
 return(0);
}

/** far_hear - Read what came from the child of @a.  Return: 1 for its byte, 0 when it died without one. */
static int far_hear(const far_ask_t *a)
{
 char said[2];                /* the whole answer is one byte */
 ssize_t got;

 do
 {
  got = read(a->rd, said, sizeof said);
 } while (got < 0 && errno == EINTR);
 return(got == 1);
}

/**
 * far_stuck_drop - @path answered: the children that still wait there asked a
 * mount that is gone.
 *
 * What the user gets: after one Save reached a folder that came back, the
 * autosave and the walks reach it too.
 */
static void far_stuck_drop(const char *path)
{
 int i;

 for (i = 0; i < FAR_STUCK_MAX; i++)
  if (far_stuck[i].path != NULL && strcmp(far_stuck[i].path, path) == 0)
   far_forget(&far_stuck[i]);
}

/** far_collect - Wait at most @ms in all for the children of @a; each that
 * ends is forgotten and, when it said its byte, marked in @answered.  The wait
 * is given up when an end of the editor is asked for, or when @heard, called as
 * answers come, says that nothing more is waited for. */
static void far_collect(far_ask_t *a, int n, int ms, char *answered,
                        int (*heard)(void *data), void *data)
{
 struct pollfd w[WPE_FAR_ASK_MAX + 1];
 long end = far_clock_ms() + ms, left;
 int i, waiting, got;

 for (;;)
 {
  for (i = 0, waiting = 0; i < n; i++)
  {
   w[i].fd = (a[i].path != NULL ? a[i].rd : -1);
   w[i].events = POLLIN;
   w[i].revents = 0;
   waiting += (a[i].path != NULL);
  }
  left = end - far_clock_ms();
  if (waiting == 0)
   return;
  w[n].fd = (far_end_fd != NULL ? (*far_end_fd)() : -1);
  w[n].events = POLLIN;
  w[n].revents = 0;
  got = poll(w, (nfds_t)n + 1, left > 0 ? (int)left : 0);
  if (got < 0 && errno == EINTR)
   continue;
  if (got <= 0 || w[n].revents != 0)
   return;
  for (i = 0; i < n; i++)
   if (w[i].revents != 0)
   {
    answered[i] = (char)far_hear(&a[i]);
    if (answered[i])
     far_stuck_drop(a[i].path);
    far_forget(&a[i]);
   }
  if (heard != NULL && !(*heard)(data))
   return;
 }
}

/** far_leave - End the child of @a, which did not answer, and remember it for the next question.
 * @since: when the wait of @ms milliseconds for it began, by far_clock_ms.  A wait cut short, by
 * an end or by the answer waited for, says nothing about the folder. */
static void far_leave(far_ask_t *a, long since, int ms)
{
 long now = far_clock_ms();
 int i, at = 0;

 if (ms > FAR_FIRST_MS && now - since >= ms)
  a->unheard = now;
 if (a->mount == 0)
  a->mount = wpe_seen_mount_number(a->path);
 wpe_far_end(a->pid);
 for (i = 0; i < FAR_STUCK_MAX; i++)
 {
  if (far_stuck[i].path == NULL)
  {
   at = i;
   break;
  }
  if (far_stuck[i].sent < far_stuck[at].sent)
   at = i;
 }
 if (far_stuck[at].path != NULL)
  far_forget(&far_stuck[at]);               /* full: the oldest is let go */
 far_stuck[at] = *a;
 a->path = NULL;
}

int wpe_far_may_send(const char *path)
{
 char key[WPE_PATH_SIZE];
 int newest, used;
 int held;

 path = far_key(path, key);
 held = far_held(path, &newest, &used);
 return(far_may_have(held, newest, used, 1));
}

int wpe_far_shut_places(const char **into, int max)
{
 char place[WPE_PATH_SIZE];
 int i, j, n = 0;

 for (i = 0; i < FAR_STUCK_MAX && n < max; i++)
 {
  if (far_stuck[i].path == NULL || wpe_path_copy(place, sizeof place, far_stuck[i].path))
   continue;
  if (wpe_far_may_send(place) || far_stuck[i].path == NULL)      /* asking may let one go */
   continue;
  for (j = 0; j < n && strcmp(into[j], place) != 0; j++)
   ;
  if (j == n)
   into[n++] = far_stuck[i].path;
 }
 return(n);
}

void wpe_far_leave_asleep(const char *path, pid_t pid, int rd, long age)
{
 char key[WPE_PATH_SIZE], old[WPE_PATH_SIZE];
 far_ask_t a;

 memset(&a, 0, sizeof a);
 a.path = strdup(far_key(path, key));
 a.pid = pid;
 a.rd = rd;
 a.sent = far_clock_ms() - age;
 if (a.path == NULL)
 {
  wpe_far_end(pid);
  close(rd);
  return;
 }
 far_leave(&a, a.sent, WPE_FAR_ANSWER_MS);
 while (read(rd, old, sizeof old) > 0)     /* what it said before is no sign that it woke */
  ;
}

void wpe_far_heard(const char *path)
{
 char key[WPE_PATH_SIZE];

 far_stuck_drop(far_key(path, key));
}

/** far_ask_all - wpe_far_answers_as_heard, for a request of the user's when @asked. */
static void far_ask_all(const char *const *path, int n, int ms, char *answered, int asked,
                        int (*heard)(void *data), void *data)
{
 far_ask_t a[WPE_FAR_ASK_MAX];
 long since;
 int i;

 if (n > WPE_FAR_ASK_MAX)
 {
  far_ask_all(path + WPE_FAR_ASK_MAX, n - WPE_FAR_ASK_MAX, ms,
              answered + WPE_FAR_ASK_MAX, asked, NULL, NULL);
  n = WPE_FAR_ASK_MAX;
 }
 for (i = 0; i < n; i++)
 {
  answered[i] = 0;
  a[i].path = NULL;
  if (ms > 0 && !far_ask_begin(path[i], asked, &a[i]))
   answered[i] = 1;
 }
 since = far_clock_ms();
 if (heard == NULL || (*heard)(data))          /* those nobody could be sent for */
  far_collect(a, n, ms, answered, heard, data);
 for (i = 0; i < n; i++)
  if (a[i].path != NULL)
   far_leave(&a[i], since, ms);
}

void wpe_far_answers_as_heard(const char *const *path, int n, int ms, char *answered,
                              int (*heard)(void *data), void *data)
{
 far_ask_all(path, n, ms, answered, 0, heard, data);
}

void wpe_far_answers_each(const char *const *path, int n, int ms, char *answered)
{
 wpe_far_answers_as_heard(path, n, ms, answered, NULL, NULL);
}

int wpe_far_answers_asked(const char *path, int ms)
{
 char yes;

 far_ask_all(&path, 1, ms, &yes, 1, NULL, NULL);
 return(yes);
}

/** far_just_silent - Did a wait for @path end without an answer only a moment ago? */
static int far_just_silent(const char *path)
{
 char key[WPE_PATH_SIZE];
 long since = far_clock_ms() - FAR_JUST_MS;
 int i, newest, used;

 path = far_key(path, key);
 if (far_held(path, &newest, &used) == 0)
  return(0);
 for (i = 0; i < FAR_STUCK_MAX; i++)
  if (far_stuck[i].path != NULL && far_stuck[i].unheard > since && strcmp(far_stuck[i].path, path) == 0)
   return(1);
 return(0);
}

/** The question that found its folder slow, and the mounts to be asked beside it. */
typedef struct {
 const char *key;                /* the folder asked about, as far_key spells it */
 char here[WPE_PATH_SIZE];       /* the working folder */
 int listed;                     /* @key is itself a mount point */
 far_ask_t *a;
 int n;
} far_beside_t;

/** far_is_beside - Is @point a mount a walk may meet with @b's folder: below
 * the working folder, or in the same folder as it? */
static int far_is_beside(const far_beside_t *b, const char *point)
{
 size_t here = strlen(b->here);
 size_t above = (size_t)(strrchr(b->key, '/') - b->key) + 1;

 if (strncmp(point, b->here, here) == 0 && point[here] == '/')
  return(1);
 return(strncmp(point, b->key, above) == 0 && strchr(point + above, '/') == NULL && point[above] != '\0');
}

/** far_note_listed - wpe_seen_mounts: is the folder asked about a mount point? */
static void far_note_listed(const char *point, void *data)
{
 far_beside_t *b = data;

 if (strcmp(point, b->key) == 0)
  b->listed = 1;
}

/** far_is_asked - Is @point one of the folders of @b already?  A folder mounted
 * twice stands in the table twice. */
static int far_is_asked(const far_beside_t *b, const char *point)
{
 int i;

 if (strcmp(point, b->key) == 0)
  return(1);
 for (i = 1; i < b->n; i++)
  if (strcmp(b->a[i].path, point) == 0)
   return(1);
 return(0);
}

/** far_send_beside - wpe_seen_mounts: send a child to @point when it is beside
 * the folder asked about and was not found silent a moment ago. */
static void far_send_beside(const char *point, void *data)
{
 far_beside_t *b = data;

 if (b->n >= WPE_FAR_ASK_MAX || !far_is_beside(b, point) || far_is_asked(b, point) || far_just_silent(point))
  return;
 if (far_ask_begin(point, 0, &b->a[b->n]))
  b->n++;
}

/** far_first_waits - far_collect: is the folder that was asked about still waited for? */
static int far_first_waits(void *data)
{
 const far_ask_t *first = data;

 return(first->path != NULL);
}

/**
 * far_ask_with_mounts - wpe_far_answers for a folder nothing is known about.
 * @path: the folder; @ms: the whole wait.
 *
 * What the user gets: a project with several dead mounts costs a walk one wait,
 * not one for each: when a mount point is slow to answer, the mounts beside it
 * are asked inside the same wait.  A folder that answers costs one child.
 * Return: 1 when it answered.
 */
static int far_ask_with_mounts(const char *path, int ms)
{
 far_ask_t a[WPE_FAR_ASK_MAX];
 char answered[WPE_FAR_ASK_MAX];
 char key[WPE_PATH_SIZE];
 far_beside_t b;
 long since;
 int i;

 memset(answered, 0, sizeof answered);
 a[0].path = NULL;
 if (!far_ask_begin(path, 0, &a[0]))
  return(1);
 far_collect(a, 1, FAR_FIRST_MS, answered, NULL, NULL);
 b.key = far_key(path, key);
 b.listed = 0;
 b.a = a;
 b.n = 1;
 if (a[0].path != NULL && b.key[0] == '/' && getcwd(b.here, sizeof b.here) != NULL)
 {
  wpe_seen_mounts(far_note_listed, &b);
  if (b.listed)
   wpe_seen_mounts(far_send_beside, &b);
 }
 since = far_clock_ms();
 if (a[0].path != NULL)
  far_collect(a, b.n, ms - FAR_FIRST_MS, answered, far_first_waits, &a[0]);
 for (i = 0; i < b.n; i++)
  if (a[i].path != NULL)
   far_leave(&a[i], since, ms - FAR_FIRST_MS);
 return(answered[0]);
}

int wpe_far_answers(const char *path, int ms)
{
 char yes;

 if (ms > FAR_KNOWN_MS && far_just_silent(path))
  ms = FAR_KNOWN_MS;                        /* one that came back answers well inside it */
 else if (ms > FAR_FIRST_MS)
  return(far_ask_with_mounts(path, ms));
 wpe_far_answers_each(&path, 1, ms, &yes);
 return(yes);
}

/** far_one_call_ms - How long one call on @path takes. */
static long far_one_call_ms(const char *path)
{
 struct statvfs v;
 long begun = far_clock_ms();

 (void)statvfs(path, &v);                  /* whatever it says: only its time counts */
 return(far_clock_ms() - begun);
}

int wpe_far_is_quick(const char *path, int ms)
{
 return(far_one_call_ms(path) <= ms || far_one_call_ms(path) <= ms);
}
