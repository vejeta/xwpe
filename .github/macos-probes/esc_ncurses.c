/* esc_ncurses.c -- what ncurses hands a program for ESC and a letter.
 *
 * The editor reads its keys through ncurses with set_escdelay(0) and tells
 * Alt-letter from a lone Esc itself (we_term.c).  This program starts a
 * curses child on a pty, writes ESC, waits a gap, writes "o", and prints the
 * codes getch() returned, for gaps of 0 to 45 ms, 20 times each.  A pair
 * returned as 27 then 111 is two keys; anything else is what ncurses made of
 * it.  It prints facts and always exits 0.
 */
#ifndef __APPLE__
#define _GNU_SOURCE
#endif
#include <curses.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define REPEATS 20
#define READ_WINDOW_MS 150        /* how long the child reads after a pair */
#define CODES_MAX 8

static void sleep_ms(int ms)
{
 struct timespec d;

 d.tv_sec = ms / 1000;
 d.tv_nsec = (ms % 1000) * 1000000L;
 nanosleep(&d, NULL);
}

/* In the child: read keys for READ_WINDOW_MS after each go-ahead byte and
   write the codes to the report pipe as text. */
static void child(int report, int go)
{
 char line[64], c;
 int code, n;

 initscr();
 raw();
 noecho();
 keypad(stdscr, TRUE);
 set_escdelay(0);
 wtimeout(stdscr, READ_WINDOW_MS);
 while (read(go, &c, 1) == 1) {
  line[0] = '\0';
  for (n = 0; n < CODES_MAX && (code = getch()) != ERR; n++)
   snprintf(line + strlen(line), sizeof line - strlen(line), "%d ", code);
  strncat(line, "\n", sizeof line - strlen(line) - 1);
  if (write(report, line, strlen(line)) < 0)
   break;
 }
 endwin();
 _exit(0);
}

static int open_pty(int *slave)
{
 int master = posix_openpt(O_RDWR | O_NOCTTY);

 if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0)
  return -1;
 *slave = open(ptsname(master), O_RDWR | O_NOCTTY);
 return *slave < 0 ? -1 : master;
}

static void one_gap(int master, int go, int report, int gap_ms)
{
 char got[64], c = 'g';
 int pair = 0, other = 0, r;
 ssize_t n;

 for (r = 0; r < REPEATS; r++) {
  if (write(go, &c, 1) < 0)
   return;
  if (write(master, "\033", 1) < 0)
   return;
  sleep_ms(gap_ms);
  if (write(master, "o", 1) < 0)
   return;
  n = read(report, got, sizeof got - 1);
  if (n <= 0)
   return;
  got[n] = '\0';
  if (!strcmp(got, "27 111 \n"))
   pair++;
  else
   other++;
 }
 printf("gap %2d ms: %d of %d as 27 then 111, %d as something else (last: %s", gap_ms, pair, REPEATS,
        other, got);
 if (!strchr(got, '\n'))
  printf("\n");
 fflush(stdout);
}

int main(void)
{
 static const int gaps[] = { 0, 5, 15, 25, 35, 45 };
 int slave, master = open_pty(&slave), go[2], rep[2];
 unsigned i;
 pid_t pid;

 if (master < 0 || pipe(go) < 0 || pipe(rep) < 0) {
  printf("no pty or pipe (errno=%d)\n", errno);
  return 0;
 }
 pid = fork();
 if (pid == 0) {
  setsid();
  ioctl(slave, TIOCSCTTY, 0);
  dup2(slave, 0);
  dup2(slave, 1);
  dup2(slave, 2);
  close(master);
  close(go[1]);
  close(rep[0]);
  setenv("TERM", "xterm", 1);
  child(rep[1], go[0]);
 }
 close(rep[1]);                   /* so the end of the child ends the read below */
 close(go[0]);
 for (i = 0; i < sizeof gaps / sizeof gaps[0]; i++)
  one_gap(master, go[1], rep[0], gaps[i]);
 close(go[1]);
 waitpid(pid, NULL, 0);
 return 0;
}
