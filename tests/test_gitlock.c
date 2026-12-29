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
#include <pthread.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../we_gitlock.h"
#include "test_watchdog.h"

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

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

/** What the holder says of itself as it starts, before it touches the folder. */
static struct {
 pid_t pid;
 int stop;                                  /* it stands still there, as in a folder that does not answer */
} *born;

/** holder_born - In every child this program forks, first of all. */
static void holder_born(void)
{
 born->pid = getpid();
 if (born->stop)
  raise(SIGSTOP);
}

/** end_and_reap - The holder is killed, and its end is taken by somebody else, as the editor's signal handler does. */
static void end_and_reap(void)
{
 kill(born->pid, SIGKILL);
 chk("the holder is killed", waitpid(born->pid, NULL, 0) == born->pid);
}

/** test_holder_killed - The holder itself is killed: the lock goes with the editor's own hand. */
static void test_holder_killed(void)
{
 int err = 0;
 WpeGitlock *l;

 put(PATH, OLD);
 l = wpe_gitlock_take(PATH, OLD, NEW, &err);
 end_and_reap();
 chk("the lock still stands", l && access(LOCK, F_OK) == 0);
 if (l)
  wpe_gitlock_free(l);
 chk("the holder killed: the lock is gone", access(LOCK, F_OK) != 0);
 chk("the holder killed: the settings are untouched", holds(PATH, OLD));
}

/** test_his_lock_stays - Our lock was taken away by hand and another git made its own: that one is not ours to
 *  remove, whether the holder lives (@killed 0) or not. */
static void test_his_lock_stays(int killed)
{
 int err = 0;
 WpeGitlock *l = wpe_gitlock_take(PATH, OLD, NEW, &err);

 if (killed)
  end_and_reap();
 unlink(LOCK);
 put(LOCK, "his");
 if (l)
  wpe_gitlock_free(l);
 chk(killed ? "holder killed: his git's lock stays" : "his git's lock stays", l && holds(LOCK, "his"));
 unlink(LOCK);
}

/** test_silent_at_the_start - The folder does not answer when the lock is asked for: the editor goes on, and a lock
 *  that is made late is taken away by who made it. */
static void test_silent_at_the_start(void)
{
 int err = 0, status = 0;

 born->stop = 1;
 chk("a silent folder: told so", !wpe_gitlock_take(PATH, OLD, NEW, &err) && err == ETIMEDOUT);
 born->stop = 0;
 kill(born->pid, SIGCONT);
 chk("a silent folder: the holder ends when it answers", waitpid(born->pid, &status, 0) == born->pid);
 chk("a silent folder: no late lock stays", access(LOCK, F_OK) != 0 && holds(PATH, OLD));
}

/** test_silent_at_the_end - The folder stops answering before the lock is given back: the same. */
static void test_silent_at_the_end(void)
{
 int err = 0, status = 0;
 WpeGitlock *l = wpe_gitlock_take(PATH, OLD, NEW, &err);

 kill(born->pid, SIGSTOP);
 waitpid(born->pid, &status, WUNTRACED);
 if (l)
  wpe_gitlock_free(l);
 kill(born->pid, SIGCONT);
 waitpid(born->pid, &status, 0);
 chk("silent at the end: the lock goes when the folder answers", l && access(LOCK, F_OK) != 0);
}

int main(void)
{
 char dir[] = "test_gitlock.XXXXXX";

 test_watchdog_arm("test_gitlock", HANG_SECONDS);
 if (!mkdtemp(dir) || chdir(dir) != 0) {
  perror(dir);
  return 2;
 }
 born = mmap(NULL, sizeof *born, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
 if (born == MAP_FAILED || pthread_atfork(NULL, NULL, holder_born) != 0)
  return 2;
 test_given_back();
 test_killed();
 test_holder_killed();
 test_his_lock_stays(0);
 test_his_lock_stays(1);
 fflush(stdout);
 test_silent_at_the_start();
 test_silent_at_the_end();
 unlink(PATH);
 if (chdir("..") != 0 || rmdir(dir) != 0)
  chk("nothing is left in the folder", 0);
 printf("test_gitlock: %s\n", fails ? "FAILED" : "all passed");
 return fails != 0;
}
