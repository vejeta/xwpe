/* @scenario SC-ai-git-door-unit
 * test_ai_gitdoor.c -- the messages between the front over a session's git and the editor (we_gitdoor.c):
 * cut ones, long ones, hostile ones, and a caller that says nothing or takes nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>

#include "linebuf.h"
#include "test_watchdog.h"
#include "../we_gitdoor.h"

#define RUN_SECONDS  20
#define SMALL_BUFFER 4096

static int failures;

/** check - Count and name a row that does not hold. */
static void check(const char *row, int got, int want)
{
 if (got == want)
  return;
 printf("FAIL %s: got %d, want %d\n", row, got, want);
 failures++;
}

/** pair - Two ends of one talk; the first one, the editor's, does not wait. */
static void pair(int fds[2])
{
 if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0 || fcntl(fds[0], F_SETFL, O_NONBLOCK) != 0)
  exit(99);
}

/** put - The other end writes the @n bytes at @bytes. */
static void put(int fd, const void *bytes, size_t n)
{
 if (send(fd, bytes, n, 0) != (ssize_t)n)
  exit(99);
}

/** head - The other end says that @total bytes follow. */
static void head(int fd, size_t total)
{
 unsigned char h[4];
 int i;

 for (i = 0; i < 4; i++)
  h[i] = (unsigned char)(total >> (8 * i));
 put(fd, h, sizeof h);
}

/** heard - What the editor makes of a message of @total announced and @n sent bytes. */
static int heard(size_t total, const void *bytes, size_t n, int closed)
{
 WpeGitdoorMsg m;
 int fds[2], got;

 memset(&m, 0, sizeof m);
 pair(fds);
 head(fds[1], total);
 if (n)
  put(fds[1], bytes, n);
 if (closed)
  close(fds[1]);
 got = wpe_gitdoor_hear(fds[0], &m);
 wpe_gitdoor_forget(&m);
 close(fds[0]);
 if (!closed)
  close(fds[1]);
 return got;
}

static void cut_rows(void)
{
 WpeGitdoorMsg m;
 int fds[2];

 memset(&m, 0, sizeof m);
 pair(fds);
 check("a caller that says nothing", wpe_gitdoor_hear(fds[0], &m), 0);
 put(fds[1], "\6\0", 2);
 check("half a head", wpe_gitdoor_hear(fds[0], &m), 0);
 put(fds[1], "\0\0ke", 4);
 check("half a message", wpe_gitdoor_hear(fds[0], &m), 0);
 put(fds[1], "ep\0\0", 4);
 check("the rest of it", wpe_gitdoor_hear(fds[0], &m), 1);
 check("its texts", m.count == 2 && strcmp(m.text[0], "keep") == 0 && strcmp(m.text[1], "") == 0 && !m.text[2], 1);
 wpe_gitdoor_forget(&m);
 close(fds[1]);
 check("an end that has gone", wpe_gitdoor_hear(fds[0], &m), -1);
 wpe_gitdoor_forget(&m);
 close(fds[0]);
 check("cut and closed", heard(10, "abc", 3, 1), -1);
}

static void hostile_rows(void)
{
 char *many = calloc(WPE_GITDOOR_TEXTS + 1, 1);

 if (!many)
  exit(99);
 check("no length", heard(0, "", 0, 0), -1);
 check("longer than allowed", heard(WPE_GITDOOR_MAX + 1, "x", 1, 0), -1);
 check("the longest a head can say", heard(0xffffffffu, "x", 1, 0), -1);
 check("no closing zero", heard(3, "abc", 3, 0), -1);
 check("too many texts", heard(WPE_GITDOOR_TEXTS + 1, many, WPE_GITDOOR_TEXTS + 1, 0), -1);
 check("the most texts", heard(WPE_GITDOOR_TEXTS, many, WPE_GITDOOR_TEXTS, 0), 1);
 free(many);
}

/** An answer to one that takes none comes back at once: the watchdog ends the run when the editor stands. */
static void say_rows(void)
{
 const char *texts[2];
 char *long_one = malloc(WPE_GITDOOR_MAX + 1);
 int fds[2], small = SMALL_BUFFER;

 if (!long_one)
  exit(99);
 memset(long_one, 'a', WPE_GITDOOR_MAX);
 long_one[WPE_GITDOOR_MAX] = '\0';
 texts[0] = WPE_GITDOOR_NO;
 texts[1] = long_one;
 pair(fds);
 check("more than a message holds is not sent", wpe_gitdoor_say(fds[0], 2, texts), -1);
 long_one[WPE_GITDOOR_MAX / 2] = '\0';
 (void)setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof small);
 check("a caller that takes nothing", wpe_gitdoor_say(fds[0], 2, texts), -1);
 close(fds[1]);
 check("a caller that has gone", wpe_gitdoor_say(fds[0], 1, texts), -1);
 close(fds[0]);
 free(long_one);
}

int main(void)
{
 test_watchdog_case("the door's rows", RUN_SECONDS);
 cut_rows();
 hostile_rows();
 say_rows();
 if (failures)
  return 1;
 puts("test_ai_gitdoor: ok");
 return 0;
}
