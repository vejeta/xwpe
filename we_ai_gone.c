/* we_ai_gone.c -- when the editor went, said by the processes that outlive it (we_ai_gone.h). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "we_ai_gone.h"
#include "we_fmt.h"

/** The first line: what the file is, and its version. */
#define GONE_NAME "xwpe editor gone 1"
#define GONE_NS_PER_MS 1000000L
#define GONE_MS_PER_S  1000LL
#define GONE_NS_PER_S  1000000000L

/* The clock that nobody sets and that runs since the boot.  macOS and NetBSD have no CLOCK_BOOTTIME; their monotonic
   clock serves, and without one a clock that was set back would go unseen. */
#if defined(CLOCK_BOOTTIME)
# define GONE_SINCE_BOOT CLOCK_BOOTTIME
#else
# define GONE_SINCE_BOOT CLOCK_MONOTONIC
#endif

/** wpe_gone_off_ms - The clock against the time since the boot (we_ai_gone.h). */
long long wpe_gone_off_ms(void)
{
 struct timespec real, since;

 if (clock_gettime(CLOCK_REALTIME, &real) == 0 && clock_gettime(GONE_SINCE_BOOT, &since) == 0)
  return (long long)(real.tv_sec - since.tv_sec) * GONE_MS_PER_S + (real.tv_nsec - since.tv_nsec) / GONE_NS_PER_MS;
 return 0;
}

/** wpe_gone_head - The head (we_ai_gone.h). */
char *wpe_gone_head(const char *run, const char *boot)
{
 return wpe_fmt_dup("%s\n%s\n%s\n", GONE_NAME, run, boot);
}

/** wpe_gone_now - The present moment (we_ai_gone.h). */
int wpe_gone_now(WpeGoneMoment *m)
{
 if (clock_gettime(CLOCK_REALTIME, &m->at) != 0) return -1;
 m->off_ms = wpe_gone_off_ms();
 return 0;
}

/** wpe_gone_between_ms - The time between two moments (we_ai_gone.h). */
long long wpe_gone_between_ms(const WpeGoneMoment *from, const WpeGoneMoment *to)
{
 return (long long)(to->at.tv_sec - from->at.tv_sec) * GONE_MS_PER_S +
        (to->at.tv_nsec - from->at.tv_nsec) / GONE_NS_PER_MS - (to->off_ms - from->off_ms);
}

/** wpe_gone_line - Make a line (we_ai_gone.h). */
size_t wpe_gone_line(char line[WPE_GONE_LINE_MAX], WpeGoneSays says, const WpeGoneMoment *m)
{
 if (wpe_fmt_whole(line, WPE_GONE_LINE_MAX, "%c %lld %ld %lld\n", (char)says, (long long)m->at.tv_sec,
                   (long)m->at.tv_nsec, m->off_ms) != WPE_FMT_OK)
  return 0;
 return strlen(line);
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

/** gone_line - Take the whole line at *@at and go behind it; @running counts the commands not yet over.  Return: 0, or -1. */
static int gone_line(WpeGone *g, const char **at, int *running)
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
  ++*running;
  return 0;
 }
 if (!g->has_command || gone_later(&m, &g->command)) g->command = m;
 g->has_command = 1;
 --*running;
 return 0;
}

/** wpe_gone_read - Read the file (we_ai_gone.h). */
void wpe_gone_read(WpeGone *g, const char *text, const char *run, const char *boot)
{
 char *head = wpe_gone_head(run, boot);
 const char *at = text;
 int running = 0, bad = !head || strncmp(text, head, strlen(head)) != 0;

 memset(g, 0, sizeof *g);
 if (!bad) at += strlen(head);
 while (!bad && strchr(at, '\n')) bad = gone_line(g, &at, &running) != 0;
 if (bad) memset(g, 0, sizeof *g);
 if (running != 0) g->has_command = 0;
 free(head);
}
