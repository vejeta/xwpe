/* we_procid.c -- which process a pid is now, and which boot this is.  See we_procid.h. */
#define WPE_PLATFORM_WANTS_PINNED_SIGNAL
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_path.h"
#define WPE_PLATFORM_WANTS_PROCESS_TABLE
#define WPE_PLATFORM_WANTS_MACHINE_ID
#include "we_platform.h"
#include "we_procid.h"
#include "we_read.h"
#include "we_testseam.h"

#define PROCID_WHAT           "process record"
#define PROCID_BOOT_TRIES     3      /* reads of a row while the boot time moves under them */
#define PROCID_EXEC_TRIES     10     /* reads of a row while its process replaces its program */
#define PROCID_EXEC_PAUSE_NS  1000000L   /* between two: the system rounds it up to its clock's tick */
#define PROCID_USEC_PER_S     1000000LL
#define PROCID_DECIMAL_BASE   10ULL
#define PROCID_SLACK_NONE     0ULL     /* two reads of one process give the same start */
#define PROCID_SLACK_CUT      1ULL   /* OpenBSD sums in nanoseconds and then cuts, so one process reads 1 apart */
#define PROCID_LETTER_FREEBSD 'f'
#define PROCID_LETTER_NETBSD  'n'
#define PROCID_LETTER_OPENBSD 'o'
#define PROCID_LETTER_MACOS   'm'
#define PROCID_NO_SHAPE       '\0'     /* the Linux tick count, and a system with no reader, have no letter */
#define PROCID_BOOT_FILE      "/proc/sys/kernel/random/boot_id"
#define PROCID_MACHINE_FILE   "/etc/machine-id"
#define PROCID_MACHINE_HEX    32     /* the digits of an id: 128 bits, dashes taken out */
#define PROCID_NAMESPACE_LINK "/proc/self/ns/pid"
#define PROCID_STAT_MAX       1023     /* the start time is in the first line; the rest of a longer record is cut */
#define PROCID_ENVIRON_MAX    (4u * 1024u * 1024u)   /* of an environment; more than a program is started with */
#define PROCID_STAT_START_FIELD 22     /* field 22 of /proc/PID/stat, counted from 1 */
#define PROCID_STAT_FIRST_FIELD 3      /* the fields after the command name start at the third */
#define PROCID_STAT_GROUP_FIELD 5      /* the number of the process's group */
#define PROCID_STAT_THREADS_FIELD 20   /* how many threads it has: 1 in one that has ended and waits */
#define PROCID_ONE_THREAD     1
#define PROCID_TABLE_FOLDER   "/proc"
#define PROCID_FIRST_PID      1L       /* the first process of the table: where it is hidden, others are too */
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
 * procid_stat_field - Where field @field of the text of /proc/PID/stat begins (at the blank before it).
 * @text: the first line of the file, NUL ended.
 * @field: its number, counted from 1; PROCID_STAT_FIRST_FIELD or later.
 * Return: the place, or NULL when the line does not reach it.
 */
static const char *procid_stat_field(const char *text, int field)
{
 const char *p = strrchr(text, ')');
 int at;

 if (!p)
  return NULL;
 p++;
 for (at = PROCID_STAT_FIRST_FIELD; at < field && p; at++)
  p = *p ? strchr(p + 1, ' ') : NULL;
 return p;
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
 const char *letter = procid_stat_field(text, PROCID_STAT_FIRST_FIELD);
 const char *p = procid_stat_field(text, PROCID_STAT_START_FIELD);
 const char *threads = procid_stat_field(text, PROCID_STAT_THREADS_FIELD);

 if (!letter || !p || !threads)
  return 0;
 while (*letter == ' ')
  letter++;
 if (!*letter)
  return 0;
 *start = strtoull(p, NULL, 10);
 *state = procid_state_of(*letter);
 if (strtol(threads, NULL, 10) > PROCID_ONE_THREAD)
  *state = WPE_PROCID_RUNNING;      /* the letter is the main thread's alone: others run on */
 return 1;
}

/**
 * procid_parse_member - Take the group and "does anything of it still run" from the text of /proc/PID/stat.
 * @text: the first line of the file, NUL ended.
 * @group: receives the number of the process's group.
 * @ended: receives 1 when no thread of the process runs any more, else 0.
 * Return: 1 when both were found, else 0.
 *
 * A process whose main thread alone has ended shows the letter of an ended one while its other
 * threads run on, so the letter counts only with no more than one thread in the line.  Pure, as
 * procid_parse_stat.
 */
static int procid_parse_member(const char *text, long *group, int *ended)
{
 const char *g = procid_stat_field(text, PROCID_STAT_GROUP_FIELD);
 const char *threads = procid_stat_field(text, PROCID_STAT_THREADS_FIELD);
 WpeProcidState state;
 unsigned long long start;

 if (!g || !threads || !procid_parse_stat(text, &state, &start))
  return 0;
 *group = strtol(g, NULL, 10);
 *ended = state == WPE_PROCID_ENDED && strtol(threads, NULL, 10) <= PROCID_ONE_THREAD;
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
 * procid_stat_text - The text of /proc/PID/stat of @pid.
 * @pid: the process.
 * @gone: receives 1 when the table has no such process, else 0.
 * Return: the text, malloc'd and not empty, or NULL.
 */
static char *procid_stat_text(long pid, int *gone)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, PROCID_STAT_MAX);
 WpeReadOutcome o;
 char path[WPE_PATH_SIZE], *buf;
 size_t got = 0;

 *gone = 0;
 if (WPE_FMT_WHOLE(path, PROCID_TABLE_FOLDER "/%ld/stat", pid) != WPE_FMT_OK)
  return NULL;
 buf = wpe_read_text(path, &ask, &got, &o);
 if (!buf) {
  *gone = o.why == WPE_READ_REFUSED_BY_SYSTEM && procid_gone_errno(o.err);
  return NULL;
 }
 if (got > 0)
  return buf;
 free(buf);
 return NULL;
}

/**
 * procid_read_stat - Read /proc/PID/stat of @pid into @out.
 * @pid: the process.
 * @out: receives the state and the start; untouched fields stay as the caller set them.
 */
static void procid_read_stat(long pid, WpeProcid *out)
{
 unsigned long long start = 0;
 WpeProcidState state = WPE_PROCID_UNKNOWN;
 int gone;
 char *text = procid_stat_text(pid, &gone);

 if (gone)
  out->state = WPE_PROCID_GONE;
 if (text && procid_parse_stat(text, &state, &start)) {
  out->state = state;
  out->start.shape = PROCID_SHAPE_TICKS;
  out->start.value = start;
 }
 free(text);
}

/** What one look at one process, or at the whole table, says of a group. */
typedef enum {
 PROCID_GROUP_NONE,        /* no member was seen */
 PROCID_GROUP_ENDED,       /* members were seen, and every one has ended */
 PROCID_GROUP_NOT_ENDED    /* one still runs, or something could not be read */
} ProcidGroupLook;

/**
 * procid_look_at_member - What the process @pid says of the group @pgid.
 * @pid: a process of the table; @pgid: the group.
 * Return: NONE for one that went meanwhile and for one of another group.
 */
static ProcidGroupLook procid_look_at_member(long pid, long pgid)
{
 long group;
 int gone, ended, whole;
 char *text = procid_stat_text(pid, &gone);

 if (!text)
  return gone ? PROCID_GROUP_NONE : PROCID_GROUP_NOT_ENDED;
 whole = procid_parse_member(text, &group, &ended);
 free(text);
 if (!whole)
  return PROCID_GROUP_NOT_ENDED;
 if (group != pgid)
  return PROCID_GROUP_NONE;
 return ended ? PROCID_GROUP_ENDED : PROCID_GROUP_NOT_ENDED;
}

#if WPE_PLATFORM_GROUP_ROWS

/**
 * procid_look_at_group - One look at the rows the system gives for the group @pgid.
 * @pgid: the group; @runs: receives a member that runs;
 * @except: a member counted as ended whether it runs or not, 0 for none.
 *
 * No row at all is an answer too: nobody is left.  macOS knows a group a moment longer than its
 * last member and then answers the null signal with "not permitted", as for somebody else's.
 */
static ProcidGroupLook procid_look_at_group(long pgid, long *runs, long except)
{
 WpePlatformProcRow *rows;
 ProcidGroupLook all = PROCID_GROUP_ENDED;
 int i, n = wpe_platform_group_rows(pgid, &rows);

 if (n < 0)
  return PROCID_GROUP_NOT_ENDED;
 for (i = 0; i < n; i++)
  if (!rows[i].ended && rows[i].pid != (long long)except) {
   *runs = (long)rows[i].pid;
   all = PROCID_GROUP_NOT_ENDED;
  }
 free(rows);
 return all;
}

#else

/**
 * procid_look_at_group - One walk over the table for the members of the group @pgid.
 * @pgid: the group; @runs: receives the member the walk stopped at, the first that runs;
 * @except: a member counted as ended whether it runs or not, 0 for none.
 */
static ProcidGroupLook procid_look_at_group(long pgid, long *runs, long except)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(PROCID_WHAT);
 WpeReadOutcome o;
 ProcidGroupLook all = PROCID_GROUP_NONE, one;
 unsigned long long pid;
 struct dirent *e;
 DIR *d = wpe_read_folder(PROCID_TABLE_FOLDER, &ask, &o);

 if (!d)
  return PROCID_GROUP_NOT_ENDED;
 while (all != PROCID_GROUP_NOT_ENDED && (e = readdir(d)) != NULL) {
  if (wpe_procid_decimal_take(e->d_name, &pid) != 0 || pid > INT_MAX)
   continue;                                    /* no process */
  one = procid_look_at_member((long)pid, pgid);
  if (one == PROCID_GROUP_NOT_ENDED && (long)pid == except)
   one = PROCID_GROUP_ENDED;
  if (one == PROCID_GROUP_NOT_ENDED)
   *runs = (long)pid;
  if (one != PROCID_GROUP_NONE)
   all = one;
 }
 closedir(d);
 return all;
}

#endif

/**
 * procid_is_ours - Is @pid a process of the user this editor runs as?  The folder of a process
 * carries its owner, and one that hides what it holds is root's there: not ours.
 * @pid: a process of the table.
 */
static int procid_is_ours(long pid)
{
 char path[WPE_PATH_SIZE];
 struct stat st;

 if (WPE_FMT_WHOLE(path, PROCID_TABLE_FOLDER "/%ld", pid) != WPE_FMT_OK)
  return 0;
 return stat(path, &st) == 0 && st.st_uid == geteuid();
}

/**
 * procid_entries_hold - Is @entry one of the NUL-ended words of @text?  A word the bound cut
 * short has no NUL of its own and is never taken.
 * @text: @got bytes; @entry: the whole word looked for.
 */
static int procid_entries_hold(const char *text, size_t got, const char *entry)
{
 size_t at = 0, len = strlen(entry), word;

 while (at < got) {
  word = strnlen(text + at, got - at);
  if (word == len && at + len < got && memcmp(text + at, entry, len) == 0)
   return 1;
  at += word + 1;
 }
 return 0;
}

/**
 * procid_forget - Overwrite what was read of another program's environment, which may hold its
 * secrets, before the memory is given back.
 */
static void procid_forget(char *text, size_t got)
{
 volatile char *at = text;

 while (got > 0)
  at[--got] = '\0';
}

/** wpe_procid_carries - See we_procid.h. */
int wpe_procid_carries(long pid, const char *entry)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, PROCID_ENVIRON_MAX);
 WpeReadOutcome o;
 char path[WPE_PATH_SIZE], *text;
 size_t got = 0;
 int holds;

 if (WPE_PLATFORM_PROC_TABLE != WPE_PLATFORM_PROC_STAT_FILE || pid <= PROCID_FIRST_PID || pid == (long)getpid() || !entry[0])
  return 0;
 if (!procid_is_ours(pid) ||
     WPE_FMT_WHOLE(path, PROCID_TABLE_FOLDER "/%ld/environ", pid) != WPE_FMT_OK)
  return 0;
 text = wpe_read_text(path, &ask, &got, &o);
 if (!text)
  return 0;
 holds = procid_entries_hold(text, got, entry);
 procid_forget(text, got);
 free(text);
 return holds;
}

/**
 * procid_runs_outside - Does the process @pid run, in another group than @except?
 * @pid: a process of the table; @except: a group, 0 for none.
 */
static int procid_runs_outside(long pid, long except)
{
 long group;
 int gone, ended, whole;
 char *text = procid_stat_text(pid, &gone);

 if (!text)
  return 0;
 whole = procid_parse_member(text, &group, &ended);
 free(text);
 return whole && !ended && (except <= 0 || group != except);
}

/** wpe_procid_tagged - See we_procid.h. */
int wpe_procid_tagged(const char *entry, long except, long *pids, int max)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_ENTRY(PROCID_WHAT);
 WpeReadOutcome o;
 unsigned long long pid;
 struct dirent *e;
 DIR *d;
 int n = 0;

 if (WPE_PLATFORM_PROC_TABLE != WPE_PLATFORM_PROC_STAT_FILE)
  return 0;
 d = wpe_read_folder(PROCID_TABLE_FOLDER, &ask, &o);
 if (!d)
  return 0;
 while (n < max && (e = readdir(d)) != NULL) {
  if (wpe_procid_decimal_take(e->d_name, &pid) != 0 || pid > INT_MAX)
   continue;                                    /* no process */
  if (procid_runs_outside((long)pid, except) && wpe_procid_carries((long)pid, entry))
   pids[n++] = (long)pid;
 }
 closedir(d);
 return n;
}

/**
 * procid_table_letter - The letter a start of table shape @table carries in a record.
 * @table: a WPE_PLATFORM_PROC_* shape.
 * Return: the letter, or PROCID_NO_SHAPE for the Linux tick count and for no reader.
 */
static char procid_table_letter(int table)
{
 switch (table) {
 case WPE_PLATFORM_PROC_KINFO_UPTIME:     return PROCID_LETTER_FREEBSD;
 case WPE_PLATFORM_PROC_KINFO2_WALL:      return PROCID_LETTER_NETBSD;
 case WPE_PLATFORM_PROC_KINFO_UPTIME_CUT: return PROCID_LETTER_OPENBSD;
 case WPE_PLATFORM_PROC_KINFO_WALL:       return PROCID_LETTER_MACOS;
 default:                                 return PROCID_NO_SHAPE;
 }
}

/**
 * procid_row_start - The start a row of a table of shape @table gives, as one number.
 * @table: the shape, which says what the row's numbers mean.
 * @row: a row the system gave.
 * Return: microseconds, 0 when the row gives none.
 *
 * Where the system keeps the uptime at fork and adds the boot time at each read (FreeBSD and
 * OpenBSD), the start is what is left after taking the boot time away: a step of the clock
 * moves both and leaves the process's start where it was.  Where it keeps the wall clock as it
 * was written (NetBSD, macOS) the start is that.  A start that is not above the boot time is
 * no start.
 */
static unsigned long long procid_row_start(int table, const WpePlatformProcRow *row)
{
 long long start = row->start_s * PROCID_USEC_PER_S + row->start_us;
 long long boot = row->boot_s * PROCID_USEC_PER_S + row->boot_us;

 if (table == WPE_PLATFORM_PROC_KINFO_UPTIME || table == WPE_PLATFORM_PROC_KINFO_UPTIME_CUT)
  start -= boot;
 return start > 0 ? (unsigned long long)start : 0;
}

/**
 * procid_row_usable - Is @row the whole row of @pid, as the system gave it?
 * @row: a row a reader filled.
 * @pid: the pid that was asked.
 *
 * A refused call, a short answer or the row of another pid is not a fact about @pid.
 */
static int procid_row_usable(const WpePlatformProcRow *row, long pid)
{
 if (row->answer != WPE_PLATFORM_PROC_ROW)
  return 0;
 if (row->got_len < row->want_len)
  return 0;
 return row->pid == (long long)pid;
}

/**
 * procid_from_row - What a row of the process table says of @pid.
 * @table: the shape of the reader that filled @row.
 * @pid: the pid that was asked.
 * @row: the answer of one attempt.
 * @out: receives the state and the start; the shape letter is always set.
 *
 * Pure: it reads nothing, so every shape is tested on every system with planted rows.  What the
 * system does not say is unknown, never a guess: a start of 0, and the state UNKNOWN.
 */
static void procid_from_row(int table, long pid, const WpePlatformProcRow *row, WpeProcid *out)
{
 out->state = WPE_PROCID_UNKNOWN;
 out->start.shape = procid_table_letter(table);
 out->start.value = 0;
 if (row->answer == WPE_PLATFORM_PROC_GONE) {
  out->state = WPE_PROCID_GONE;
  return;
 }
 if (!procid_row_usable(row, pid))
  return;
 out->start.value = procid_row_start(table, row);
 if (row->ended) {                     /* a zombie may have lost its start: it has still ended */
  out->state = WPE_PROCID_ENDED;
  return;
 }
 if (out->start.value != 0)
  out->state = WPE_PROCID_RUNNING;
}

typedef void (*ProcidRowReader)(long pid, WpePlatformProcRow *row);

/**
 * wpe_procid_exec_pause - See we_procid.h.
 *
 * The system tells nobody when an exec is over: the one thing to do is to look or send again.
 */
void wpe_procid_exec_pause(void)
{
 const struct timespec moment = { 0, PROCID_EXEC_PAUSE_NS };

 (void)nanosleep(&moment, NULL);
}

/** wpe_procid_kill - See we_procid.h. */
int wpe_procid_kill(pid_t target, int sig)
{
 int tries, sent = kill(target, sig);

 if (sent != 0 || sig != SIGKILL)
  return sent;
 for (tries = 1; tries < WPE_PLATFORM_KILL_TRIES; tries++) {
  wpe_procid_exec_pause();
  if (kill(target, sig) != 0)
   break;                               /* nobody is left: the one before was enough */
 }
 return sent;
}

/**
 * procid_read_past_exec - Read a row, again while the process is replacing its program.
 * @reader: one attempt at one row; @pid: the process; @row: receives the last attempt's row.
 *
 * What the user gets: a program that is just starting another is not taken for one whose start
 * cannot be read, which would be left running.
 */
static void procid_read_past_exec(ProcidRowReader reader, long pid, WpePlatformProcRow *row)
{
 int tries;

 for (tries = 0; tries < PROCID_EXEC_TRIES; tries++) {
  if (tries > 0)
   wpe_procid_exec_pause();
  memset(row, 0, sizeof *row);
  reader(pid, row);
  if (!row->in_exec)
   return;
 }
}

/**
 * procid_read_settled - Read a row while the boot time does not move under the read.
 * @reader: one attempt at one row.
 * @pid: the process.
 * @row: receives the row of the attempt that settled, or a refusal.
 * Return: 1 when a row settled, 0 when the boot time moved at every one of PROCID_BOOT_TRIES.
 *
 * A start kept as uptime is read together with the boot time, and a clock step between the two
 * reads makes the difference wrong.  The step is rare and over at once, so the read is made
 * again at once, without waiting; a boot time that will not hold still gives no start.
 */
static int procid_read_settled(ProcidRowReader reader, long pid, WpePlatformProcRow *row)
{
 int tries;

 for (tries = 0; tries < PROCID_BOOT_TRIES; tries++) {
  procid_read_past_exec(reader, pid, row);
  if (!row->boot_moved)
   return 1;
 }
 memset(row, 0, sizeof *row);
 row->answer = WPE_PLATFORM_PROC_REFUSED;
 return 0;
}

/**
 * procid_read_table - Read @pid from the system's process table into @out.
 * @pid: the process.
 * @out: receives the state and the start.
 */
static void procid_read_table(long pid, WpeProcid *out)
{
 WpePlatformProcRow row;

 procid_read_settled(wpe_platform_proc_row, pid, &row);
 procid_from_row(WPE_PLATFORM_PROC_TABLE, pid, &row, out);
}

/**
 * procid_start_unknown_by_seam - Is the process table to be treated as refusing every read?
 *
 * The seam procid-start-unknown lets a row on Linux play a system whose table gives nothing,
 * so the "start unknown now" half of the liveness table runs where the reader exists.
 */
static int procid_start_unknown_by_seam(void)
{
 return wpe_test_fault_count(WPE_TEST_FAULT_PROCID_START_UNKNOWN) != 0;
}

/** wpe_procid_read - See we_procid.h. */
void wpe_procid_read(long pid, WpeProcid *out)
{
 out->state = WPE_PROCID_UNKNOWN;
 out->start.shape = procid_table_letter(WPE_PLATFORM_PROC_TABLE);
 out->start.value = 0;
 if (pid < 1) {
  out->state = WPE_PROCID_GONE;
  return;
 }
 if (procid_start_unknown_by_seam())
  return;
 if (WPE_PLATFORM_PROC_TABLE == WPE_PLATFORM_PROC_STAT_FILE)   /* the Linux file is read only on Linux */
  procid_read_stat(pid, out);
 else if (WPE_PLATFORM_PROC_TABLE != WPE_PLATFORM_PROC_NONE)
  procid_read_table(pid, out);
}

/**
 * wpe_procid_group_ended - See we_procid.h.
 *
 * The walk is made twice: a member can start another and end while the first walk is between the
 * two, and the walk would then see only the one that ended.  The other is there from the start of
 * the second walk.
 */
int wpe_procid_group_ended(long pgid, long *runs, long except)
{
 WpeProcid first;

 if ((WPE_PLATFORM_PROC_TABLE != WPE_PLATFORM_PROC_STAT_FILE && !WPE_PLATFORM_GROUP_ROWS) ||
     pgid <= PROCID_FIRST_PID)
  return 0;
 wpe_procid_read(PROCID_FIRST_PID, &first);
 if (first.state != WPE_PROCID_RUNNING)
  return 0;
 /* Only the walk over the table is long enough to be worth a look at the noted member first. */
 if (!WPE_PLATFORM_GROUP_ROWS && *runs > 0 && procid_look_at_member(*runs, pgid) == PROCID_GROUP_NOT_ENDED)
  return 0;
 *runs = 0;
 return procid_look_at_group(pgid, runs, except) == PROCID_GROUP_ENDED &&
        procid_look_at_group(pgid, runs, except) == PROCID_GROUP_ENDED;
}

/** wpe_procid_own_start - See we_procid.h. */
void wpe_procid_own_start(WpeProcidStart *out)
{
 WpeProcid me;

 wpe_procid_read((long)getpid(), &me);
 *out = me.start;
}

/** wpe_procid_own_word - See we_procid.h. */
int wpe_procid_own_word(char *word, size_t n, const char *name, unsigned long count)
{
 WpeProcidStart me;

 word[0] = '\0';
 if (WPE_PLATFORM_PROC_TABLE != WPE_PLATFORM_PROC_STAT_FILE)
  return -1;
 wpe_procid_own_start(&me);
 if (me.value &&
     wpe_fmt_whole(word, n, "%s%ld.%llu.%lu", name, (long)getpid(), me.value, count) == WPE_FMT_OK)
  return 0;
 word[0] = '\0';
 return -1;
}

/** wpe_procid_marked_runs - See we_procid.h. */
int wpe_procid_marked_runs(const WpeProcidMark *mark)
{
 WpeProcid now;

 wpe_procid_read(mark->pid, &now);
 return now.state == WPE_PROCID_RUNNING && wpe_procid_same_start(&mark->start, &now.start) == 1;
}

/**
 * procid_slack - How far apart two reads of one process's start may be, in the unit of @shape.
 * @shape: the start's shape letter.
 *
 * A real platform difference: OpenBSD sums the uptime at fork and the boot time in nanoseconds
 * and then cuts to microseconds, so the same process can read one microsecond apart after a
 * step of the clock.  Two processes with one pid whose starts are one microsecond apart cannot
 * exist.  Every other shape gives one value at every read.
 */
static unsigned long long procid_slack(char shape)
{
 if (shape == PROCID_LETTER_OPENBSD)
  return PROCID_SLACK_CUT;
 return PROCID_SLACK_NONE;
}

/** wpe_procid_same_start - See we_procid.h. */
int wpe_procid_same_start(const WpeProcidStart *recorded, const WpeProcidStart *now)
{
 unsigned long long apart;

 if (recorded->value == 0 || now->value == 0 || recorded->shape != now->shape)
  return WPE_PROCID_NOT_COMPARED;
 apart = recorded->value > now->value ? recorded->value - now->value : now->value - recorded->value;
 return apart <= procid_slack(now->shape);
}

/**
 * procid_letter_is_shape - Is @c the letter of a shape a record may carry?
 * @c: a character.
 */
static int procid_letter_is_shape(char c)
{
 return c == PROCID_LETTER_FREEBSD || c == PROCID_LETTER_NETBSD || c == PROCID_LETTER_OPENBSD ||
        c == PROCID_LETTER_MACOS;
}

/** wpe_procid_decimal_take - See we_procid.h. */
int wpe_procid_decimal_take(const char *s, unsigned long long *out)
{
 unsigned long long v = 0;
 unsigned digit;

 if (!*s)
  return -1;
 for (; *s; s++) {
  if (*s < '0' || *s > '9')
   return -1;
  digit = (unsigned)(*s - '0');
  if (v > (ULLONG_MAX - digit) / PROCID_DECIMAL_BASE)
   return -1;
  v = v * PROCID_DECIMAL_BASE + digit;
 }
 *out = v;
 return 0;
}

/** wpe_procid_start_put - See we_procid.h. */
int wpe_procid_start_put(char *word, size_t n, const WpeProcidStart *s)
{
 if (s->shape == PROCID_NO_SHAPE)
  return wpe_fmt_whole(word, n, "%llu", s->value) == WPE_FMT_OK ? 0 : -1;
 if (!procid_letter_is_shape(s->shape))
  return -1;
 return wpe_fmt_whole(word, n, "%c%llu", s->shape, s->value) == WPE_FMT_OK ? 0 : -1;
}

/** wpe_procid_start_take - See we_procid.h. */
int wpe_procid_start_take(const char *word, WpeProcidStart *out)
{
 char shape = PROCID_NO_SHAPE;
 const char *digits = word;
 unsigned long long value;

 if (procid_letter_is_shape(word[0])) {
  shape = word[0];
  digits++;
 }
 if (wpe_procid_decimal_take(digits, &value) != 0)
  return -1;
 out->shape = shape;
 out->value = value;
 return 0;
}

/**
 * procid_boot_from_errno - The boot word for a boot id the system's call could not give.
 * @err: the errno of the call.
 * Return: WPE_PROCID_NO_BOOT when the running kernel does not know the name (ENOENT: it has no
 * boot id, so the boot check stays out for good), else "" (it has one and said no this time:
 * ENXIO before the random pool is seeded, ENOMEM, and the rest).
 *
 * Neither word ever makes a record "of another boot".  A record written with "" in that early
 * window only loses its boot check.
 */
static const char *procid_boot_from_errno(int err)
{
 return err == ENOENT ? WPE_PROCID_NO_BOOT : "";
}

/**
 * procid_boot_from_system - The boot word of a system that has no boot file: its own call's answer, or the word of no id.
 * @out: receives the word.
 * @n: its size.
 */
static void procid_boot_from_system(char *out, size_t n)
{
 int err = wpe_platform_boot_id(out, n);
 const char *word;

 if (err == 0)
  return;
 word = procid_boot_from_errno(err);
 if (wpe_fmt_whole(out, n, "%s", word) != WPE_FMT_OK && n > 0)
  out[0] = '\0';
}

/** procid_boot_id - The kernel's id of this boot alone (see wpe_procid_boot for the word a record keeps). */
static void procid_boot_id(char *out, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, WPE_PROCID_BOOT_MAX - 1);
 WpeReadOutcome o;
 size_t got = 0;
 char *text;

 if (wpe_test_fault_count(WPE_TEST_FAULT_PROCID_BOOT_UNKNOWN) != 0) {    /* the seam: no id can be read now */
  if (n > 0)
   out[0] = '\0';
  return;
 }
 if (!WPE_PLATFORM_BOOT_FILE) {   /* the Linux file is read only on Linux; elsewhere the system's own call, or none */
  procid_boot_from_system(out, n);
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

/** wpe_procid_machine_take - See we_procid.h. */
int wpe_procid_machine_take(const char *raw, char *out, size_t n)
{
 size_t len = 0, i;
 int same = 1;

 if (n < PROCID_MACHINE_HEX + 1)
  return -1;
 for (i = 0; raw[i] != '\0' && raw[i] != '\n' && raw[i] != '\r'; i++) {
  char c = raw[i];

  if (c == '-')
   continue;
  if (c >= 'A' && c <= 'F')
   c = (char)(c - 'A' + 'a');
  if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) || len == PROCID_MACHINE_HEX)
   return -1;
  out[len++] = c;
 }
 if (len != PROCID_MACHINE_HEX)
  return -1;
 for (i = 1; i < len; i++)
  if (out[i] != out[0])
   same = 0;
 if (same)                          /* all zeros, all f: the id of a mould, not of a machine */
  return -1;
 out[len] = '\0';
 return 0;
}

/**
 * procid_machine_by_call - The id of a system that gives one by a call: its host uuid, or else its first
 * network card's address written as the last digits of an id.
 *
 * When the user benefits: a run that a killed editor left is offered at the next start also where the host
 * uuid is for root alone, as on NetBSD; a machine with no id offers nothing.
 * A uuid that can be read and is no id (32 zeros, as in a FreeBSD jail) stays none: the jails of one host
 * share its card and its boot, and one would take the running editor of another for gone.
 * @raw/@n: receive it ("" when none).
 */
static void procid_machine_by_call(char *raw, size_t n)
{
 unsigned char card[WPE_PLATFORM_CARD_BYTES];

 if (wpe_platform_machine_id(raw, n) == 0)
  return;
 raw[0] = '\0';
 if (wpe_platform_card_address(card) != 0)
  return;
 if (wpe_fmt_whole(raw, n, "%020d%02x%02x%02x%02x%02x%02x", 0, card[0], card[1], card[2], card[3], card[4],
                   card[5]) != WPE_FMT_OK)
  raw[0] = '\0';
}

/**
 * procid_machine_raw - The id the system gives, as it gives it.
 * @raw/@n: receive it ("" when none).
 */
static void procid_machine_raw(char *raw, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT(PROCID_WHAT, WPE_PROCID_MACHINE_MAX - 1);
 WpeReadOutcome o;
 size_t got = 0;
 char *text;

 raw[0] = '\0';
 if (wpe_test_fault_count(WPE_TEST_FAULT_PROCID_MACHINE_ZEROS) != 0) {   /* the seam: an id many machines share */
  if (wpe_fmt_whole(raw, n, "%032d", 0) != WPE_FMT_OK) raw[0] = '\0';
  return;
 }
 if (!WPE_PLATFORM_BOOT_FILE) {     /* the system's own call: the BSDs' and macOS's host uuid */
  procid_machine_by_call(raw, n);
  return;
 }
 text = wpe_read_text(PROCID_MACHINE_FILE, &ask, &got, &o);
 if (!text)
  return;
 got = strnlen(text, n - 1);
 memcpy(raw, text, got);
 raw[got] = '\0';
 free(text);
}

/** wpe_procid_machine - See we_procid.h. */
void wpe_procid_machine(char *out, size_t n)
{
 char raw[WPE_PROCID_MACHINE_MAX];

 if (n == 0)
  return;
 out[0] = '\0';
 if (wpe_test_fault_count(WPE_TEST_FAULT_PROCID_MACHINE_UNKNOWN) != 0)   /* the seam: this machine has no id */
  return;
 procid_machine_raw(raw, sizeof raw);
 if (wpe_procid_machine_take(raw, out, n) != 0)    /* an id many machines share is no id */
  out[0] = '\0';
}

/* The kernel names the first pid namespace of a boot by this inode, always (PROC_PID_INIT_INO). */
#define PROCID_PIDNS_PREFIX     "pid:["
#define PROCID_PIDNS_INITIAL    4026531836ULL
#define PROCID_WORLD_SEP        '/'

/** wpe_procid_pidns_tag - See we_procid.h. */
void wpe_procid_pidns_tag(const char *ns, char *out, size_t n)
{
 unsigned long long ino;
 const char *digits;
 char *end;

 if (n == 0)
  return;
 out[0] = '\0';
 if (strncmp(ns, PROCID_PIDNS_PREFIX, strlen(PROCID_PIDNS_PREFIX)) != 0)
  return;
 digits = ns + strlen(PROCID_PIDNS_PREFIX);
 ino = strtoull(digits, &end, PROCID_DECIMAL_BASE);
 if (end == digits || *end != ']' || ino == PROCID_PIDNS_INITIAL)
  return;
 (void)wpe_fmt_shown(out, n, "%llu", ino);
}

/** wpe_procid_boot - See we_procid.h. */
void wpe_procid_boot(char *out, size_t n)
{
 char ns[WPE_PROCID_BOOT_MAX], tag[WPE_PROCID_BOOT_MAX];
 size_t len;

 procid_boot_id(out, n);
 len = strlen(out);
 if (len == 0 || strcmp(out, WPE_PROCID_NO_BOOT) == 0)
  return;
 wpe_procid_namespace(ns, sizeof ns);
 wpe_procid_pidns_tag(ns, tag, sizeof tag);
 if (tag[0] == '\0' || len + 1 + strlen(ns) >= n)
  return;
 out[len] = PROCID_WORLD_SEP;
 memcpy(out + len + 1, ns, strlen(ns) + 1);
}

/** wpe_procid_namespace - See we_procid.h. */
void wpe_procid_namespace(char *out, size_t n)
{
 ssize_t len;

 if (n == 0)
  return;
 out[0] = '\0';
 if (!WPE_PLATFORM_BOOT_FILE)
  return;
 len = readlink(PROCID_NAMESPACE_LINK, out, n - 1);
 out[len > 0 ? (size_t)len : 0] = '\0';
}

/**
 * procid_boot_word_is_id - Is @word a boot id, and not the absence of one?
 * @word: a boot word: an id, "" (not read) or WPE_PROCID_NO_BOOT (the system has none).
 */
static int procid_boot_word_is_id(const char *word)
{
 return word[0] != '\0' && strcmp(word, WPE_PROCID_NO_BOOT) != 0;
}

/** procid_id_len - The length of the boot id at the start of a boot word (the rest, after the separator, is the world). */
static size_t procid_id_len(const char *word)
{
 return strcspn(word, "/");
}

/** wpe_procid_other_boot - See we_procid.h. */
int wpe_procid_other_boot(const char *recorded, const char *now)
{
 size_t a = procid_id_len(recorded), b = procid_id_len(now);

 return procid_boot_word_is_id(recorded) && procid_boot_word_is_id(now) && (a != b || strncmp(recorded, now, a) != 0);
}

/** wpe_procid_other_world - See we_procid.h. */
int wpe_procid_other_world(const char *recorded, const char *now)
{
 return procid_boot_word_is_id(recorded) && procid_boot_word_is_id(now) && !wpe_procid_other_boot(recorded, now) &&
        strcmp(recorded, now) != 0;
}

/** wpe_procid_mark - See we_procid.h. */
void wpe_procid_mark(long pid, WpeProcidMark *out)
{
 WpeProcid now;

 wpe_procid_read(pid, &now);
 out->pid = pid;
 out->start = now.start;
}

/**
 * procid_still_marked - Does the number of @mark name the process that was marked?  0 also
 * when a start is unknown: nothing is done to a process on a doubt.
 * @mark: a mark.
 */
static int procid_still_marked(const WpeProcidMark *mark)
{
 WpeProcid now;

 wpe_procid_read(mark->pid, &now);
 return now.state != WPE_PROCID_GONE && wpe_procid_same_start(&mark->start, &now.start) == 1;
}

/**
 * procid_pin - Hold the process @pid names now.
 * @pid: a process number; @refused: set when the system says the number names no process.
 * Return: the descriptor, or WPE_PROCID_UNPINNED.
 */
static int procid_pin(long pid, int *refused)
{
 int held = WPE_PROCID_UNPINNED;

 *refused = 0;
#if WPE_PLATFORM_PINNED_SIGNAL
 if (wpe_test_fault_count(WPE_TEST_FAULT_PROCID_NO_PIN) != 0)
  return WPE_PROCID_UNPINNED;
 held = wpe_platform_pin((pid_t)pid);
 if (held < 0)
 {
  *refused = errno == ESRCH || errno == EINVAL;
  held = WPE_PROCID_UNPINNED;          /* any other failure: a system without the call */
 }
#else
 (void)pid;
#endif
 return held;
}

/** wpe_procid_hold_marked - See we_procid.h. */
int wpe_procid_hold_marked(const WpeProcidMark *mark)
{
 int refused;
 int held = procid_pin(mark->pid, &refused);

 if (!refused && procid_still_marked(mark))
  return held;                  /* pinned before the look, so what was compared is what is held */
 if (held >= 0)
  close(held);
 return WPE_PROCID_ANOTHER;
}

/** wpe_procid_hold_tagged - See we_procid.h. */
int wpe_procid_hold_tagged(long pid, const char *entry, WpeProcidMark *mark)
{
 int held;

 wpe_procid_mark(pid, mark);
 held = wpe_procid_hold_marked(mark);
 if (held < 0)
  return WPE_PROCID_ANOTHER;
 if (wpe_procid_carries(pid, entry))
  return held;
 close(held);
 return WPE_PROCID_ANOTHER;
}

/** wpe_procid_signal_held - See we_procid.h. */
int wpe_procid_signal_held(int held, int sig)
{
#if WPE_PLATFORM_PINNED_SIGNAL
 if (held >= 0)
  return wpe_platform_pin_signal(held, sig);
#else
 (void)held;
 (void)sig;
#endif
 return -1;
}

/**
 * wpe_procid_signal_marked - See we_procid.h.
 *
 * Nobody keeps the number for the editor here, so the process is asked for again before each signal: one that
 * the first signal ended may have left its number to a stranger by the next.
 */
int wpe_procid_signal_marked(const WpeProcidMark *mark, int held, int sig)
{
 int tries;

 if (held >= 0)
  return wpe_procid_signal_held(held, sig);
 if (held != WPE_PROCID_UNPINNED || !procid_still_marked(mark) || kill((pid_t)mark->pid, sig) != 0)
  return -1;
 for (tries = 1; sig == SIGKILL && tries < WPE_PLATFORM_KILL_TRIES; tries++) {
  wpe_procid_exec_pause();
  if (!procid_still_marked(mark) || kill((pid_t)mark->pid, sig) != 0)
   break;
 }
 return 0;
}

/** wpe_procid_marked_there - See we_procid.h. */
int wpe_procid_marked_there(const WpeProcidMark *mark, int held)
{
 if (held == WPE_PROCID_UNPINNED)
  return procid_still_marked(mark);
 /* another user's program cannot be signalled, and is there all the same */
 return held >= 0 && (wpe_procid_signal_held(held, 0) == 0 || errno == EPERM);
}
