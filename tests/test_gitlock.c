/* test_gitlock.c -- git's lock on a settings file goes away with the editor that held it.
 *
 * A process stands for the editor: it takes the lock, leaves the file as a
 * write that was cut would, and is killed.  What the user finds is read here.
 *
 * Links we_gitlock.c and the child owner; no editor.
 */
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../we_gitlock.h"
#include "test_watchdog.h"

#define HANG_SECONDS 30
#define OLD   "[core]\n\tbare = false\n"
#define NEW   OLD "[user]\n\tname = New\n"
#define HIS   "[user]\n\tname = His\n"
#define PATH  "config"
#define LOCK  "config.lock"
#define SIDE  "config.side"

static int fails;

static void chk(const char *what, int ok)
{
 if (!ok) {
  printf("FAIL: %s\n", what);
  fails++;
 }
}

/** put - Make @path hold @text and no more. */
static void put(const char *path, const char *text)
{
 FILE *f = fopen(path, "w");

 if (!f || fputs(text, f) < 0 || fclose(f) != 0) {
  perror(path);
  exit(2);
 }
}

/** holds - Does @path hold exactly @text? */
static int holds(const char *path, const char *text)
{
 char now[256];
 FILE *f = fopen(path, "r");
 size_t n = f ? fread(now, 1, sizeof now - 1, f) : 0;

 now[n] = '\0';
 if (f)
  fclose(f);
 return f && strcmp(now, text) == 0;
}

/** killed_in_the_write - A process takes the lock, leaves @left in the file, @writing or not, and is killed. */
static void killed_in_the_write(const char *left, int writing)
{
 int ready[2], err = 0;
 char byte = 0;
 pid_t pid;

 put(PATH, OLD);
 put(SIDE, NEW);
 if (pipe(ready) != 0)
  exit(2);
 pid = fork();
 if (pid == 0) {
  WpeGitlock *l = wpe_gitlock_take(PATH, OLD, NEW, &err);

  if (!l)
   _exit(1);
  strcpy(wpe_gitlock_aside(l)->aside, SIDE);
  wpe_gitlock_aside(l)->made = 1;
  wpe_gitlock_writing(l, writing);
  put(PATH, left);
  if (access(LOCK, F_OK) == 0 && write(ready[1], "k", 1) != 1)
   _exit(1);
  kill(getpid(), SIGKILL);
 }
 close(ready[1]);
 chk("the lock stands during the write", read(ready[0], &byte, 1) == 1 && byte == 'k');
 waitpid(pid, NULL, 0);
 while (access(LOCK, F_OK) == 0)            /* the holder's last act; the watchdog ends a wait for nothing */
  sched_yield();
 close(ready[0]);
 chk("the side file is gone", access(SIDE, F_OK) != 0);
}

/** test_killed - Whatever moment the kill comes in, the file is whole and is what it should be. */
static void test_killed(void)
{
 killed_in_the_write(OLD, 1);
 chk("no byte changed: the old text stays", holds(PATH, OLD));
 killed_in_the_write("[core]\n\tba", 1);
 chk("cut short: the new text whole", holds(PATH, NEW));
 killed_in_the_write(NEW "e\n", 1);
 chk("a tail of the old one left: the new text whole", holds(PATH, NEW));
 killed_in_the_write(HIS, 0);
 chk("not our write yet: what another program wrote stays", holds(PATH, HIS));
}

/** test_given_back - A lock is there while it is held, gone after, and another's is left alone. */
static void test_given_back(void)
{
 int err = 0;
 WpeGitlock *l;

 put(PATH, OLD);
 l = wpe_gitlock_take(PATH, OLD, NEW, &err);
 chk("taken", l && !err && access(LOCK, F_OK) == 0);
 chk("a second one is refused", !wpe_gitlock_take(PATH, OLD, NEW, &err) && err == EEXIST);
 if (l)
  wpe_gitlock_free(l);
 chk("gone when it is given back", access(LOCK, F_OK) != 0);
 chk("nothing written", holds(PATH, OLD));
 put(LOCK, "his");
 err = 0;
 chk("his git's lock is respected", !wpe_gitlock_take(PATH, OLD, NEW, &err) && err == EEXIST && holds(LOCK, "his"));
 unlink(LOCK);
 err = 0;
 chk("no folder: the reason is told", !wpe_gitlock_take("none/config", OLD, NEW, &err) && err == ENOENT);
}

int main(void)
{
 char dir[] = "test_gitlock.XXXXXX";

 test_watchdog_arm("test_gitlock", HANG_SECONDS);
 if (!mkdtemp(dir) || chdir(dir) != 0) {
  perror(dir);
  return 2;
 }
 test_given_back();
 test_killed();
 unlink(PATH);
 if (chdir("..") != 0 || rmdir(dir) != 0)
  chk("nothing is left in the folder", 0);
 printf("test_gitlock: %s\n", fails ? "FAILED" : "all passed");
 return fails != 0;
}
