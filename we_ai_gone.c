/* we_ai_gone.c -- when the editor went, said by the processes that outlive it (we_ai_gone.h). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "we_ai_gone.h"
#include "we_fmt.h"

/** The first line: what the file is, and its version. */
#define GONE_NAME "xwpe editor gone 1"
#define GONE_LINE_MAX 96            /* a letter, three numbers, and the end */
#define GONE_NS_PER_MS 1000000L
#define GONE_MS_PER_S  1000LL
#define GONE_NS_PER_S  1000000000L

/** wpe_gone_off_ms - The clock against the time since the boot (we_ai_gone.h). */
long long wpe_gone_off_ms(void)
{
#ifdef CLOCK_BOOTTIME
 struct timespec real, since;

 if (clock_gettime(CLOCK_REALTIME, &real) == 0 && clock_gettime(CLOCK_BOOTTIME, &since) == 0)
  return (long long)(real.tv_sec - since.tv_sec) * GONE_MS_PER_S + (real.tv_nsec - since.tv_nsec) / GONE_NS_PER_MS;
#endif
 return 0;
}

/** wpe_gone_head - The head (we_ai_gone.h). */
char *wpe_gone_head(const char *run, const char *boot)
{
 return wpe_fmt_dup("%s\n%s\n%s\n", GONE_NAME, run, boot);
}

/** wpe_gone_say - Add a line (we_ai_gone.h). */
void wpe_gone_say(int fd, WpeGoneSays says)
{
 char line[GONE_LINE_MAX];
 struct timespec at;
 ssize_t put;

 if (fd < 0 || clock_gettime(CLOCK_REALTIME, &at) != 0 ||
     WPE_FMT_WHOLE(line, "%c %lld %ld %lld\n", (char)says, (long long)at.tv_sec, (long)at.tv_nsec, wpe_gone_off_ms()) != WPE_FMT_OK)
  return;
 do
  put = write(fd, line, strlen(line));      /* in one piece: other keepers add to the same file */
 while (put < 0 && errno == EINTR);
}

/** gone_number - The number at *@at, which @ends ends, and go behind it.  Return: 0, or -1 when it is none. */
static int gone_number(const char **at, char ends, long long least, long long most, long long *out)
{
 char *end;

 if (**at != '-' && (**at < '0' || **at > '9')) return -1;
 errno = 0;
 *out = strtoll(*at, &end, 10);
 if (errno != 0 || end == *at || *end != ends || *out < least || *out > most) return -1;
 *at = end + 1;
 return 0;
}

/** gone_later - Is the moment @a after @b? */
static int gone_later(const WpeGoneMoment *a, const WpeGoneMoment *b)
{
 if (a->at.tv_sec != b->at.tv_sec) return a->at.tv_sec > b->at.tv_sec;
 return a->at.tv_nsec > b->at.tv_nsec;
}

/** gone_line - Take the whole line at *@at and go behind it; @open counts the commands not yet over.  Return: 0, or -1. */
static int gone_line(WpeGone *g, const char **at, int *open)
{
 const char says = **at;
 long long sec, nsec;
 WpeGoneMoment m;

 if ((says != WPE_GONE_EDITOR && says != WPE_GONE_COMMAND) || (*at)[1] != ' ') return -1;
 *at += 2;
 if (gone_number(at, ' ', 0, LLONG_MAX, &sec) != 0 || gone_number(at, ' ', 0, GONE_NS_PER_S - 1, &nsec) != 0 ||
     gone_number(at, '\n', LLONG_MIN, LLONG_MAX, &m.off_ms) != 0) return -1;
 m.at.tv_sec = (time_t)sec;
 m.at.tv_nsec = (long)nsec;
 if (says == WPE_GONE_EDITOR) {
  if (!g->has_editor || gone_later(&g->editor, &m)) g->editor = m;
  g->has_editor = 1;
  ++*open;
  return 0;
 }
 if (!g->has_command || gone_later(&m, &g->command)) g->command = m;
 g->has_command = 1;
 --*open;
 return 0;
}

/** wpe_gone_read - Read the file (we_ai_gone.h). */
void wpe_gone_read(WpeGone *g, const char *text, const char *run, const char *boot)
{
 char *head = wpe_gone_head(run, boot);
 const char *at = text;
 int open = 0, bad = !head || strncmp(text, head, strlen(head)) != 0;

 memset(g, 0, sizeof *g);
 if (!bad) at += strlen(head);
 while (!bad && strchr(at, '\n')) bad = gone_line(g, &at, &open) != 0;
 if (bad) memset(g, 0, sizeof *g);
 if (open != 0) g->has_command = 0;
 free(head);
}
