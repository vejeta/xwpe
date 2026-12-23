/* we_procid.c -- which process a pid is now, and which boot this is.  See we_procid.h. */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
  memset(row, 0, sizeof *row);
  reader(pid, row);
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

/** wpe_procid_own_start - See we_procid.h. */
void wpe_procid_own_start(WpeProcidStart *out)
{
 WpeProcid me;

 wpe_procid_read((long)getpid(), &me);
 *out = me.start;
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
  if (wpe_platform_machine_id(raw, n) != 0)
   raw[0] = '\0';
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
