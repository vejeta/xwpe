/* test_far.c -- the child that did not answer is signalled only while its
 * number is still its own.
 *
 * wpe_far_end looks whether the child runs and then kills it.  The editor's
 * SIGCHLD handler reaps every child, so a child that ends between the two
 * would free its number for another process of the user before the signal
 * went.  The signal is replaced here by one that ends the child itself first,
 * waits for the end, and then asks whose the number is.
 *
 * Links we_far.c and the child owner; no editor.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "../we_child.h"
#include "../we_far.h"
#include "../we_read.h"
#include "../we_seen.h"
#include "test_watchdog.h"

#define HANG_SECONDS 30

static int fails;
static int sends;
static int still_ours;

static void chk(const char *what, long got, long want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

/* The handler the editor installs, in its essentials. */
static void on_child(int sig)
{
 (void)sig;
 wpe_child_reap_now();
}

/* Sends nothing that matters: the child ends first, as one whose mount let go would. */
static int send_after_the_child_ended(pid_t pid, int sig)
{
 siginfo_t si;

 (void)sig;
 sends++;
 kill(pid, SIGKILL);
 while (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT) != 0 && errno == EINTR)
  ;
 still_ours = (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) == 0);
 return 0;
}

static pid_t start_sleeper(void)
{
 pid_t pid = fork();

 if (pid == 0)
 {
  pause();
  _exit(0);
 }
 return pid;
}

/* @scenario SC-editor-end-150 */
static void test_the_number_is_still_ours_when_the_signal_goes(void)
{
 pid_t pid = start_sleeper();

 sends = 0;
 still_ours = 0;
 wpe_far_end(pid);
 chk("a running child is signalled once", sends, 1);
 chk("its number was not reaped before the signal", still_ours, 1);
}

/* @scenario SC-editor-end-151 */
static void test_a_reaped_child_is_not_signalled(void)
{
 pid_t pid = fork();

 if (pid == 0)
  _exit(0);
 while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
  ;
 sends = 0;
 wpe_far_end(pid);
 chk("a child already reaped gets no signal", sends, 0);
}

/* Run in every child the program forks once it is registered. */
static void die_at_birth(void)
{
 raise(SIGKILL);
}

/* @scenario SC-editor-end-153 -- registers the handler for good: run it last. */
static void test_a_killed_child_is_not_an_answer(void)
{
 chk("a folder that answers", wpe_far_answers("/", WPE_FAR_ANSWER_MS), 1);
 chk("the fork handler is registered", pthread_atfork(NULL, NULL, die_at_birth), 0);
 chk("a child killed before its byte is no answer", wpe_far_answers("/", WPE_FAR_ANSWER_MS), 0);
}

static int asked;

static int count_an_ask(const char *folder, int ms)
{
 (void)folder; (void)ms;
 asked++;
 return 1;
}

/* Every F9 and Open sent a child to each mount on the way, a disk of this machine too. */
static void test_a_mount_of_this_machine_is_not_asked(void)
{
 if (!wpe_seen_is_mount_point(AT_FDCWD, "/proc") || !wpe_seen_mount_is_local("/proc"))
 {
  printf("SKIP: this system does not tell the kind of a mount\n");
  return;
 }
 wpe_read_set_far_hook(count_an_ask, count_an_ask);
 chk("the way to a file of /proc is good", wpe_read_path_silent_asked("/proc/version"), 0);
 chk("/proc itself is good", wpe_read_mount_silent("/proc"), 0);
 chk("nobody was sent to ask", asked, 0);
 wpe_read_set_far_hook(NULL, NULL);
}

int main(void)
{
 test_watchdog_case("test_far: a wait for a child never ended", HANG_SECONDS);
 chk("a local folder is quick", wpe_far_is_quick("/", WPE_FAR_ANSWER_MS), 1);
 chk("no call takes less than no time", wpe_far_is_quick("/", -1), 0);
 test_a_mount_of_this_machine_is_not_asked();
 chk("the handler is installed", wpe_child_sigchld_install(on_child), 0);
 wpe_far_kill_set(send_after_the_child_ended);
 test_the_number_is_still_ours_when_the_signal_goes();
 test_a_reaped_child_is_not_signalled();
 wpe_far_kill_set(NULL);
 test_a_killed_child_is_not_an_answer();
 if (fails)
 {
  printf("%d failure(s)\n", fails);
  return 1;
 }
 printf("ok\n");
 return 0;
}
