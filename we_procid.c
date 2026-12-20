/* we_procid.c -- which process a pid is now, and which boot this is.  See we_procid.h. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_path.h"
#include "we_platform.h"
#include "we_procid.h"
#include "we_read.h"

#define PROCID_WHAT           "process record"
#define PROCID_BOOT_FILE      "/proc/sys/kernel/random/boot_id"
#define PROCID_STAT_MAX       1023     /* the start time is in the first line; the rest of a longer record is cut */
#define PROCID_STAT_START_FIELD 22     /* field 22 of /proc/PID/stat, counted from 1 */
#define PROCID_STAT_FIRST_FIELD 3      /* the fields after the command name start at the third */
#define PROCID_STAT_ZOMBIE    'Z'
#define PROCID_STAT_DEAD      'X'
#define PROCID_SHAPE_TICKS    0        /* the start is a tick count since the boot */

/**
 * procid_state_of - What a state letter of /proc/PID/stat says of the whole process.
 * @letter: the letter after the command name.
 *
 * What the user gets: an editor that ended and was not waited for is told from one that runs.
 */
static WpeProcidState procid_state_of(char letter)
{
 if (letter == PROCID_STAT_ZOMBIE || letter == PROCID_STAT_DEAD)
  return WPE_PROCID_ENDED;
 return WPE_PROCID_RUNNING;
}

/**
 * procid_parse_stat - Take the state and the start time from the text of /proc/PID/stat.
 * @text: the first line of the file, NUL ended.
 * @state: receives RUNNING or ENDED.
 * @start: receives field 22, the clock ticks from the boot to the process's start.
 * Return: 1 when both were found, else 0 (nothing is set).
 *
 * The fields are counted from the last ')', so a command name that holds spaces or parentheses
 * does not move them.  Pure: it reads nothing, so every line can be planted in a test.
 */
static int procid_parse_stat(const char *text, WpeProcidState *state, unsigned long long *start)
{
 const char *p = strrchr(text, ')');
 const char *letter;
 int field;

 if (!p)
  return 0;
 p++;
 letter = p;
 while (*letter == ' ')
  letter++;
 if (!*letter)
  return 0;
 for (field = PROCID_STAT_FIRST_FIELD; field < PROCID_STAT_START_FIELD && p; field++)
  p = *p ? strchr(p + 1, ' ') : NULL;
 if (!p)
  return 0;
 *start = strtoull(p, NULL, 10);
 *state = procid_state_of(*letter);
 return 1;
}

/**
 * procid_gone_errno - Does this errno of a read of /proc/PID/stat say the pid is not in the table?
 * @err: the errno the read gave.
 */
static int procid_gone_errno(int err)
{
 return err == ENOENT || err == ESRCH;
}

/**
 * procid_read_stat - Read /proc/PID/stat of @pid into @out.
 * @pid: the process.
 * @out: receives the state and the start; untouched fields stay as the caller set them.
 */
static void procid_read_stat(long pid, WpeProcid *out)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, PROCID_STAT_MAX);
 WpeReadOutcome o;
 char path[WPE_PATH_SIZE], *buf;
 unsigned long long start = 0;
 WpeProcidState state = WPE_PROCID_UNKNOWN;
 size_t got = 0;

 if (WPE_FMT_WHOLE(path, "/proc/%ld/stat", pid) != WPE_FMT_OK)
  return;
 buf = wpe_read_text(path, &ask, &got, &o);
 if (!buf) {
  if (o.why == WPE_READ_REFUSED_BY_SYSTEM && procid_gone_errno(o.err))
   out->state = WPE_PROCID_GONE;
  return;
 }
 if (got > 0 && procid_parse_stat(buf, &state, &start)) {
  out->state = state;
  out->start.shape = PROCID_SHAPE_TICKS;
  out->start.value = start;
 }
 free(buf);
}

/** wpe_procid_read - See we_procid.h. */
void wpe_procid_read(long pid, WpeProcid *out)
{
 out->state = WPE_PROCID_UNKNOWN;
 out->start.shape = PROCID_SHAPE_TICKS;
 out->start.value = 0;
 if (pid < 1) {
  out->state = WPE_PROCID_GONE;
  return;
 }
 if (WPE_HAS_PROCESS_START)      /* the Linux file is read only where the fact says the system has it */
  procid_read_stat(pid, out);
}

/** wpe_procid_own_start - See we_procid.h. */
void wpe_procid_own_start(WpeProcidStart *out)
{
 WpeProcid me;

 wpe_procid_read((long)getpid(), &me);
 *out = me.start;
}

/** wpe_procid_same_start - See we_procid.h. */
int wpe_procid_same_start(const WpeProcidStart *recorded, const WpeProcidStart *now)
{
 if (recorded->value == 0 || now->value == 0 || recorded->shape != now->shape)
  return WPE_PROCID_NOT_COMPARED;
 return recorded->value == now->value;
}

/** wpe_procid_boot - See we_procid.h. */
void wpe_procid_boot(char *out, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, WPE_PROCID_BOOT_MAX - 1);
 WpeReadOutcome o;
 size_t got = 0;
 char *text;

 if (!WPE_HAS_BOOT_ID) {
  if (wpe_fmt_whole(out, n, "%s", WPE_PROCID_NO_BOOT) != WPE_FMT_OK && n > 0)
   out[0] = '\0';
  return;
 }
 out[0] = '\0';
 text = wpe_read_text(PROCID_BOOT_FILE, &ask, &got, &o);
 if (!text)
  return;
 got = strnlen(text, n - 1);
 memcpy(out, text, got);
 out[got] = '\0';
 free(text);
 out[strcspn(out, "\r\n")] = '\0';
}

/**
 * procid_boot_word_is_id - Is @word a boot id, and not the absence of one?
 * @word: a boot word: an id, "" (not read) or WPE_PROCID_NO_BOOT (the system has none).
 */
static int procid_boot_word_is_id(const char *word)
{
 return word[0] != '\0' && strcmp(word, WPE_PROCID_NO_BOOT) != 0;
}

/** wpe_procid_other_boot - See we_procid.h. */
int wpe_procid_other_boot(const char *recorded, const char *now)
{
 return procid_boot_word_is_id(recorded) && procid_boot_word_is_id(now) && strcmp(recorded, now) != 0;
}
