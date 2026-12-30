/* test_walk_list.c -- a walk where the table of mounts is a list, as on the BSDs and macOS.
 *
 * The table is the test's own (tests/mount_shim.h).  The folder "mnt" plays a
 * network mount that has gone away: who opens it never comes back, and what it
 * holds open stays open, as in a kernel that waits for the server.
 *
 * A mount the table names: one walk lists all the rest.  A mount it misses:
 * the folder is passed by after a few looks, and the project is not given up.
 */
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "interpose.h"
#include "test_watchdog.h"
#include "../we_walk.h"

#define HANG_SECONDS 90
#define PATH_ROOM    1024
#define FOLDERS      6          /* each holds in/f.txt, looked at after every folder of the top */
#define SLEEPER_S    60         /* a sleeper of a test that broke off ends by itself */
#define LISTED_MS    20000      /* at most, for a walk that must find everything */
#define LOOK_MS      300        /* long enough for a child to be known as asleep */
#define LOOKS        5          /* more than may sleep in one folder */
#define FAR_NAME     "mnt"

static int fails;
static pid_t tester;

/** sleep_as_dead - Never answer; a second process keeps the pipe open when this one is ended. */
static void sleep_as_dead(void)
{
 unsigned int left = SLEEPER_S;

 (void)fork();
 while (left > 0)
  left = sleep(left);
 _exit(0);
}

int openat(int dirfd, const char *path, int flags, ...)
{
 WPE_HOOK_GUARD(openat);
 va_list more;
 mode_t mode;

 va_start(more, flags);
 mode = (flags & O_CREAT) ? (mode_t)va_arg(more, int) : 0;
 va_end(more);
 if (getpid() != tester && strcmp(path, FAR_NAME) == 0)
  sleep_as_dead();
 return(WPE_REAL(openat)(dirfd, path, flags, mode));
}
WPE_HOOK_TWIN_OPENAT

static void chk(const char *what, long got, long want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %ld, want %ld\n", what, got, want);
 fails++;
}

/** table_is - Write the table of mounts: the root, and @more. */
static void table_is(const char *file, const char *more)
{
 FILE *f = fopen(file, "w");

 if (f == NULL)
 {
  fails++;
  return;
 }
 fprintf(f, "d / ufs rw 1 0\n%s", more);
 fclose(f);
}

/** names_after - Walk for @ms at most.  Return: how many files were listed. */
static size_t names_after(int ms)
{
 WpeWalkBounds may = { 100, 100, 8 };
 WpeWalk *w = wpe_walk_start(&may);
 size_t n = 0;

 if (w == NULL)
  return(0);
 (void)wpe_walk_settle(w, ms);
 (void)wpe_walk_names(w, &n);
 wpe_walk_stop(w);
 wpe_walk_free(w);
 return(n);
}

int main(void)
{
 const char *tmp = getenv("TMPDIR");
 char base[PATH_ROOM], made[PATH_ROOM], table[PATH_ROOM + 16], line[PATH_ROOM + 64], name[64];
 int i;
 FILE *f;

 snprintf(made, sizeof made, "%s/walklist.XXXXXX", tmp != NULL ? tmp : "/tmp");
 if (mkdtemp(made) == NULL || realpath(made, base) == NULL || chdir(base) != 0 || mkdir(FAR_NAME, 0700) != 0)
 {
  printf("FAIL no folder to work in\n");
  return(1);
 }
 test_watchdog_arm("test_walk_list: a walk never came back", HANG_SECONDS);
 tester = getpid();
 for (i = 0; i < FOLDERS; i++)
 {
  snprintf(name, sizeof name, "d%d", i);
  chk("a folder", mkdir(name, 0700), 0);
  snprintf(name, sizeof name, "d%d/in", i);
  chk("a folder in it", mkdir(name, 0700), 0);
  snprintf(name, sizeof name, "d%d/in/f.txt", i);
  f = fopen(name, "w");
  if (f != NULL)
   fclose(f);
 }
 snprintf(table, sizeof table, "%s/.table", base);
 setenv("WPE_MOUNT_SHIM_TABLE", table, 1);
 snprintf(line, sizeof line, "far:/x %s/%s nfs rw 2 0\n", base, FAR_NAME);

 table_is(table, line);
 chk("a dead mount of the table: files beside it", (long)names_after(LOOK_MS * LOOKS), FOLDERS);
 table_is(table, "");
 for (i = 0; i < LOOKS; i++)
  (void)names_after(LOOK_MS);
 chk("a dead mount the table misses: files beside it after a few looks", (long)names_after(LISTED_MS), FOLDERS);

 for (i = 0; i < FOLDERS; i++)
 {
  snprintf(name, sizeof name, "d%d/in/f.txt", i);
  (void)unlink(name);
  snprintf(name, sizeof name, "d%d/in", i);
  (void)rmdir(name);
  snprintf(name, sizeof name, "d%d", i);
  (void)rmdir(name);
 }
 (void)unlink(table);
 (void)rmdir(FAR_NAME);
 (void)chdir("/");
 (void)rmdir(base);
 printf("test_walk_list: %d failure(s)\n", fails);
 return(fails > 0 ? 1 : 0);
}
