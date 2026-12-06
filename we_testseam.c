/* we_testseam.c -- the one owner of the seams a test arms through the
 * environment (see we_testseam.h for the grammar and the invariants).
 *
 * Nothing here counts an allocation or refuses one.  The owner reads the
 * three variables once, says what they asked for, and refuses to let a test
 * run on a value it cannot read.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "we_fmt.h"
#include "we_testseam.h"

/* What the three variables are called: the only place they are written. */
#define SEAM_GUARD_VAR "XWPE_TEST_SEAMS"
#define SEAM_FAULT_VAR "XWPE_TEST_FAULT"
#define SEAM_CRASH_VAR "XWPE_TEST_CRASH"
#define SEAM_GUARD_ON "1"
#define SEAM_CRASH_ON "1"

#define SEAM_NOTE_MAX 4
#define SEAM_NOTE_SIZE 160
#define SEAM_LINE_SIZE 640

/* Every row of the table, by id. */
#define SEAM_NAME_ROW(id, name, entry, built, what) name,
/* Every name, each led by a space, for the line that refuses a name. */
#define SEAM_LIST_ROW(id, name, entry, built, what) " " name
#define SEAM_ENTRY_ROW(id, name, entry, built, what) entry,
#define SEAM_BUILT_ROW(id, name, entry, built, what) built,
static const char *const seam_names[] = { WPE_TEST_FAULTS(SEAM_NAME_ROW) };
static const int seam_takes_entry[] = { WPE_TEST_FAULTS(SEAM_ENTRY_ROW) };
static const int seam_built[] = { WPE_TEST_FAULTS(SEAM_BUILT_ROW) };
static const char seam_known_names[] = WPE_TEST_FAULTS(SEAM_LIST_ROW);

/* What this run was asked for.  All zero until a begin has run (I1). */
static int seam_guard_on;
static int seam_fault_armed;
static WpeTestFaultSpec seam_fault;
static int seam_crash_wanted;
static char seam_notes[SEAM_NOTE_MAX][SEAM_NOTE_SIZE];
static int seam_note_count;

/**
 * seam_reset - Forget every answer, so a begin starts clean.
 */
static void seam_reset(void)
{
 seam_guard_on = 0;
 seam_fault_armed = 0;
 memset(&seam_fault, 0, sizeof seam_fault);
 seam_crash_wanted = 0;
 seam_note_count = 0;
}

/**
 * seam_add_note - Keep one line for the trace.
 * @text: the line, without a newline.
 */
static void seam_add_note(const char *text)
{
 if (seam_note_count >= SEAM_NOTE_MAX)
  return;
 wpe_fmt_shown(seam_notes[seam_note_count], SEAM_NOTE_SIZE, "%s", text);
 seam_note_count++;
}

/**
 * seam_find_name - The row a name belongs to.
 * @name: the bytes before the colon.
 * @len: how many there are.
 *
 * The whole name is compared, byte for byte: "undo" is not "undo2" and a
 * name is never cut short.
 * Return: the id, or WPE_TEST_FAULT_COUNT for a name no row has.
 */
static int seam_find_name(const char *name, size_t len)
{
 int id;

 for (id = 0; id < WPE_TEST_FAULT_COUNT; id++)
  if (strlen(seam_names[id]) == len && memcmp(seam_names[id], name, len) == 0)
   return id;
 return WPE_TEST_FAULT_COUNT;
}

/**
 * seam_read_number - Read a decimal number that ends where a caller says.
 * @text: where the digits start.
 * @out: receives the value.
 * @end: receives where the digits stopped.
 *
 * Digits only: no sign, no space, no hexadecimal prefix.  A number out of
 * 1 to 1000000 is refused, an overflow included.
 * Return: 1 when a number in range was read, else 0.
 */
static int seam_read_number(const char *text, int *out, const char **end)
{
 char *stop;
 long value;

 if (text[0] < '0' || text[0] > '9')
  return 0;
 errno = 0;
 value = strtol(text, &stop, 10);
 if (errno != 0 || value < WPE_TEST_FAULT_COUNT_MIN || value > WPE_TEST_FAULT_COUNT_MAX)
  return 0;
 *out = (int)value;
 *end = stop;
 return 1;
}

/**
 * seam_parse_entry - Read what follows "@" in a fault value.
 * @text: the bytes after the '@'.
 * @spec: receives the entry.
 *
 * Return: OK, or BAD_ENTRY when it is not a number in range or has text
 * after it.
 */
static WpeTestFaultParse seam_parse_entry(const char *text, WpeTestFaultSpec *spec)
{
 const char *end;

 if (!seam_read_number(text, &spec->entry, &end) || *end != '\0')
  return WPE_TEST_PARSE_BAD_ENTRY;
 return WPE_TEST_PARSE_OK;
}

/**
 * seam_parse_tail - Read the count and the optional entry of a fault value.
 * @text: the bytes after the ':'.
 * @spec: receives the count and the entry; spec->id is already set.
 *
 * Return: the reason it was refused, or OK.
 */
static WpeTestFaultParse seam_parse_tail(const char *text, WpeTestFaultSpec *spec)
{
 const char *end;

 if (!seam_read_number(text, &spec->count, &end))
  return WPE_TEST_PARSE_BAD_COUNT;
 spec->entry = 1;
 if (*end == '\0')
  return WPE_TEST_PARSE_OK;
 if (*end != '@')
  return WPE_TEST_PARSE_BAD_COUNT;
 if (!seam_takes_entry[spec->id])
  return WPE_TEST_PARSE_ENTRY_NOT_TAKEN;
 return seam_parse_entry(end + 1, spec);
}

/**
 * wpe_test_fault_parse - Read one XWPE_TEST_FAULT value.
 * @text: the value, "<name>:<N>" or "<name>:<N>@<k>".
 * @out: receives the fault when the value is good.
 *
 * Lets a test run only on a value that means one thing: a typo in a name or
 * a count never turns into an editor with no fault.
 * Return: OK, or the reason the value was refused.
 */
WpeTestFaultParse wpe_test_fault_parse(const char *text, WpeTestFaultSpec *out)
{
 const char *colon;
 int id;

 if (text[0] == '\0')
  return WPE_TEST_PARSE_EMPTY;
 colon = strchr(text, ':');
 if (colon == NULL)
  return WPE_TEST_PARSE_NO_COLON;
 id = seam_find_name(text, (size_t)(colon - text));
 if (id == WPE_TEST_FAULT_COUNT)
  return WPE_TEST_PARSE_UNKNOWN_NAME;
 if (!seam_built[id])
  return WPE_TEST_PARSE_NOT_BUILT;
 out->id = (WpeTestFault)id;
 return seam_parse_tail(colon + 1, out);
}

/**
 * wpe_test_crash_parse - Read one XWPE_TEST_CRASH value.
 * @text: the value.
 *
 * Return: OK for "1", BAD_CRASH for anything else, the empty string included.
 */
WpeTestFaultParse wpe_test_crash_parse(const char *text)
{
 if (strcmp(text, SEAM_CRASH_ON) == 0)
  return WPE_TEST_PARSE_OK;
 return WPE_TEST_PARSE_BAD_CRASH;
}

/**
 * seam_unknown_name_line - The refusal line for a name no row has.
 * @buf: receives the part after the value.
 * @size: its size.
 * @text: the whole value.
 */
static void seam_unknown_name_line(char *buf, size_t size, const char *text)
{
 const char *colon = strchr(text, ':');
 int len = (int)(colon != NULL ? (size_t)(colon - text) : strlen(text));

 wpe_fmt_shown(buf, size, "no fault is named '%.*s' (known:%s)", len, text,
               seam_known_names);
}

/**
 * seam_missing_part - What a build lacks for the fault a value names.
 * @text: the whole value, whose name is known and not built.
 *
 * Return: the words that follow "no" in the refusal line.
 */
static const char *seam_missing_part(const char *text)
{
 if (seam_find_name(text, (size_t)(strchr(text, ':') - text)) == WPE_TEST_FAULT_KEYQ)
  return "native Wayland backend";
 return "Cairo with Pango";
}

/**
 * seam_reason_text - The words for a reason.
 * @buf: receives the words.
 * @size: its size.
 * @text: the value that was refused.
 * @reason: why.
 */
static void seam_reason_text(char *buf, size_t size, const char *text, WpeTestFaultParse reason)
{
 switch (reason)
 {
 case WPE_TEST_PARSE_EMPTY:
  wpe_fmt_shown(buf, size, "the value is empty; write <name>:<N>");
  break;
 case WPE_TEST_PARSE_NO_COLON:
  wpe_fmt_shown(buf, size, "write <name>:<N>, with a ':' after the name");
  break;
 case WPE_TEST_PARSE_UNKNOWN_NAME:
  seam_unknown_name_line(buf, size, text);
  break;
 case WPE_TEST_PARSE_NOT_BUILT:
  wpe_fmt_shown(buf, size, "this build has no '%.*s' (no %s)",
                (int)(strchr(text, ':') - text), text, seam_missing_part(text));
  break;
 case WPE_TEST_PARSE_BAD_COUNT:
  wpe_fmt_shown(buf, size, "the count after ':' is not a number from %d to %d",
                WPE_TEST_FAULT_COUNT_MIN, WPE_TEST_FAULT_COUNT_MAX);
  break;
 case WPE_TEST_PARSE_ENTRY_NOT_TAKEN:
  wpe_fmt_shown(buf, size, "this fault takes no '@<entry>'");
  break;
 case WPE_TEST_PARSE_BAD_ENTRY:
  wpe_fmt_shown(buf, size, "the entry after '@' is not a number from %d to %d",
                WPE_TEST_FAULT_COUNT_MIN, WPE_TEST_FAULT_COUNT_MAX);
  break;
 case WPE_TEST_PARSE_BAD_CRASH:
  wpe_fmt_shown(buf, size, "the only value is %s", SEAM_CRASH_ON);
  break;
 case WPE_TEST_PARSE_OK:
  buf[0] = '\0';
  break;
 }
}

/**
 * wpe_test_seams_reason_line - The one line a refused value is told in.
 * @buf: receives the line, without a newline.
 * @size: its size.
 * @program: the editor's name.
 * @variable: the variable that was refused.
 * @text: its value.
 * @reason: why.
 *
 * What the test author gets: the variable, the value and the reason in one
 * line, so a row that stops at start says what to correct.
 * Return: @buf.
 */
char *wpe_test_seams_reason_line(char *buf, size_t size, const char *program,
                                 const char *variable, const char *text,
                                 WpeTestFaultParse reason)
{
 char why[SEAM_LINE_SIZE / 2];

 seam_reason_text(why, sizeof why, text, reason);
 wpe_fmt_shown(buf, size, "%s: %s '%s': %s", program, variable, text, why);
 return buf;
}

/**
 * seam_refuse - Say on stderr that a value was refused.
 * @program: the editor's name.
 * @variable: the variable.
 * @text: its value.
 * @reason: why.
 *
 * Return: WPE_TEST_SEAMS_EXIT, the status the caller leaves with.
 */
static int seam_refuse(const char *program, const char *variable, const char *text,
                       WpeTestFaultParse reason)
{
 char line[SEAM_LINE_SIZE];

 fprintf(stderr, "%s\n", wpe_test_seams_reason_line(line, sizeof line, program,
                                                    variable, text, reason));
 return WPE_TEST_SEAMS_EXIT;
}

/**
 * seam_note_ignored - Note which seam variables a run without the guard
 * left alone.
 * @guard: the guard's value, or NULL.
 * @fault: the fault variable's value, or NULL.
 * @crash: the crash variable's value, or NULL.
 *
 * A developer who forgot the guard finds out from the trace file he asked
 * for; the run itself says nothing.
 */
static void seam_note_ignored(const char *guard, const char *fault, const char *crash)
{
 if (guard != NULL)
  seam_add_note("test seams off: " SEAM_GUARD_VAR " is not 1");
 if (fault != NULL)
  seam_add_note("test seams off: " SEAM_FAULT_VAR " ignored");
 if (crash != NULL)
  seam_add_note("test seams off: " SEAM_CRASH_VAR " ignored");
}

/**
 * seam_note_armed - Note what a run with the guard was asked for.
 */
static void seam_note_armed(void)
{
 char note[SEAM_NOTE_SIZE];

 if (seam_fault_armed)
 {
  WPE_FMT_SHOWN(note, "test seams on: fault %s:%d", seam_names[seam_fault.id],
                seam_fault.count);
  seam_add_note(note);
 }
 else
  seam_add_note("test seams on: no fault");
 if (seam_crash_wanted)
  seam_add_note("test seams on: crash wanted");
}

/**
 * seam_arm - Read the fault and the crash of a run with the guard.
 * @program: the editor's name.
 * @fault: the fault variable's value, or NULL.
 * @crash: the crash variable's value, or NULL.
 *
 * Return: 0, or WPE_TEST_SEAMS_EXIT after the line on stderr.
 */
static int seam_arm(const char *program, const char *fault, const char *crash)
{
 WpeTestFaultSpec spec;
 WpeTestFaultParse reason;

 if (fault != NULL)
 {
  memset(&spec, 0, sizeof spec);
  reason = wpe_test_fault_parse(fault, &spec);
  if (reason != WPE_TEST_PARSE_OK)
   return seam_refuse(program, SEAM_FAULT_VAR, fault, reason);
  seam_fault = spec;
  seam_fault_armed = 1;
 }
 if (crash != NULL)
 {
  reason = wpe_test_crash_parse(crash);
  if (reason != WPE_TEST_PARSE_OK)
   return seam_refuse(program, SEAM_CRASH_VAR, crash, reason);
  seam_crash_wanted = 1;
 }
 seam_note_armed();
 return 0;
}

/**
 * wpe_test_seams_begin_from - Decide what this run was asked for, from the
 * three values given.
 * @program: the editor's name, for the line on stderr.
 * @guard: the guard's value, or NULL.
 * @fault: the fault's value, or NULL.
 * @crash: the crash's value, or NULL.
 *
 * Return: 0, or WPE_TEST_SEAMS_EXIT when the guard is on and a value cannot
 * be read.
 */
int wpe_test_seams_begin_from(const char *program, const char *guard,
                              const char *fault, const char *crash)
{
 seam_reset();
 if (guard == NULL || strcmp(guard, SEAM_GUARD_ON) != 0)
 {
  seam_note_ignored(guard, fault, crash);
  return 0;
 }
 seam_guard_on = 1;
 if (seam_arm(program, fault, crash) != 0)
 {
  seam_reset();
  return WPE_TEST_SEAMS_EXIT;
 }
 return 0;
}

/**
 * wpe_test_seams_begin - Read the test variables once, at the start of a run.
 * @program: the editor's name (argv[0]).
 *
 * What the user gets: an editor that ignores a stray test variable.  What a
 * test gets: the fault or the crash it asked for, or a refusal to start on a
 * value that means nothing.  The only function that reads the environment.
 * Return: 0, or WPE_TEST_SEAMS_EXIT after the reason on stderr.
 */
int wpe_test_seams_begin(const char *program)
{
 return wpe_test_seams_begin_from(program, getenv(SEAM_GUARD_VAR),
                                  getenv(SEAM_FAULT_VAR), getenv(SEAM_CRASH_VAR));
}

/** wpe_test_seams_on - 1 when this run is a test run. */
int wpe_test_seams_on(void)
{
 return seam_guard_on;
}

/**
 * wpe_test_fault_count - The count a test gave for a fault.
 * @id: the fault.
 *
 * Return: N, or 0 when the guard is off or another fault (or none) is armed.
 */
int wpe_test_fault_count(WpeTestFault id)
{
 if (!seam_guard_on || !seam_fault_armed || seam_fault.id != id)
  return 0;
 return seam_fault.count;
}

/**
 * wpe_test_fault_entry - The entry a test gave for a fault.
 * @id: the fault.
 *
 * Return: k, 1 without "@k", or 0 when the fault is not armed.
 */
int wpe_test_fault_entry(WpeTestFault id)
{
 if (!seam_guard_on || !seam_fault_armed || seam_fault.id != id)
  return 0;
 return seam_fault.entry;
}

/** wpe_test_crash_wanted - 1 when the test asked the editor to crash itself. */
int wpe_test_crash_wanted(void)
{
 return seam_guard_on && seam_crash_wanted;
}

/**
 * wpe_test_fault_name - The name of a fault, as a trace line prints it.
 * @id: the fault.
 *
 * Return: the table's name, or "none" for an id out of range.
 */
const char *wpe_test_fault_name(WpeTestFault id)
{
 if ((int)id < 0 || (int)id >= WPE_TEST_FAULT_COUNT)
  return "none";
 return seam_names[id];
}

/**
 * wpe_test_seams_note - One line for the trace.
 * @n: which line, from 0.
 *
 * Return: the line, or NULL after the last.
 */
const char *wpe_test_seams_note(int n)
{
 if (n < 0 || n >= seam_note_count)
  return NULL;
 return seam_notes[n];
}
