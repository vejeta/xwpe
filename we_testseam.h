/* we_testseam.h -- the one owner of the seams a test arms through the
 * environment.
 *
 * A test of the running editor asks for a fault (memory refused at a named
 * point) or for a crash through three variables:
 *
 *   XWPE_TEST_SEAMS = "1"                        the guard
 *   XWPE_TEST_FAULT = <name> ":" <N> [ "@" <k> ] one fault
 *   XWPE_TEST_CRASH = "1"                        the editor kills itself
 *
 * What the user gets: a stray XWPE_TEST_FAULT or XWPE_TEST_CRASH left in a
 * shell does nothing to the editor, because both are honoured only when the
 * test harness also sets the guard.  What the test author gets: with the
 * guard, a value that cannot be read (a typo in a fault name, a count that is
 * not a number) stops the editor at its start with one line on stderr and
 * status 2, so a row never runs against an editor that has no fault.
 *
 * Invariants:
 *  I1. Before wpe_test_seams_begin has run, and whenever the guard is off,
 *      every query answers 0: no seam fires in a run that is not a test run.
 *  I2. After a begin that returned 0 with the guard on, the armed fault is
 *      one row of the table with a count in range, or none.
 *  I3. No other product source reads or names the three variables.
 *  I4. The owner counts nothing and refuses nothing itself.  It answers what
 *      was asked; each seam keeps its own counter and its own effect.
 *
 * The file needs the C library and the formatted-text owner (we_fmt.c) only,
 * so a unit test that links a seam file links the owner and that one file.
 */
#ifndef WE_TESTSEAM_H
#define WE_TESTSEAM_H

#include <stddef.h>

/* Where a seam is built: always, only with the Cairo palette route (which
   is compiled with Cairo and Pango both, and so with X11), or only with the
   native Wayland backend. */
#define WPE_SEAM_ALWAYS 1
#if defined(HAVE_CAIRO) && defined(HAVE_PANGO)
#define WPE_SEAM_CAIRO 1
#else
#define WPE_SEAM_CAIRO 0
#endif
/* ... or only with the native Wayland backend. */
#ifdef HAVE_WAYLAND
#define WPE_SEAM_WAYLAND 1
#else
#define WPE_SEAM_WAYLAND 0
#endif

/* The most a count or an entry may be, and the least. */
#define WPE_TEST_FAULT_COUNT_MAX 1000000
#define WPE_TEST_FAULT_COUNT_MIN 1

/* The status the editor leaves with when a value is refused at start. */
#define WPE_TEST_SEAMS_EXIT 2

/* The one place a fault name is written.  The first twelve are the text
   owner's points, in the order of E_BUFFER_FAULT_* (we_buffer.h), which
   we_buffer.c ties to these ids at compile time.
   X(id, name, takes "@k", built, what N counts) */
#define WPE_TEST_FAULTS(X) \
 X(BLOCK_MOVE, "block-move", 1, WPE_SEAM_ALWAYS, "the first block move or delete: allocations refused from the Nth on") \
 X(UNDO_ACTION, "undo", 1, WPE_SEAM_ALWAYS, "the first undo: allocations refused from the Nth on") \
 X(REDO, "redo", 1, WPE_SEAM_ALWAYS, "the first redo: allocations refused from the Nth on") \
 X(BLOCK_COPY, "block-copy", 1, WPE_SEAM_ALWAYS, "the first block copy or paste: allocations refused from the Nth on") \
 X(READ, "read", 1, WPE_SEAM_ALWAYS, "the first read of a file into a window: allocations refused from the Nth on") \
 X(INDENT, "indent", 1, WPE_SEAM_ALWAYS, "the first Tab or Backspace with auto-indent: allocations refused from the Nth on") \
 X(ENTER, "enter", 1, WPE_SEAM_ALWAYS, "the first Enter with auto-indent: allocations refused from the Nth on") \
 X(SHIFT, "shift", 1, WPE_SEAM_ALWAYS, "the first block shift: allocations refused from the Nth on") \
 X(HELP_MARKS, "help-marks", 1, WPE_SEAM_ALWAYS, "the first help-marks command: allocations refused from the Nth on") \
 X(CHANGE_ALL, "change-all", 1, WPE_SEAM_ALWAYS, "the first Search > Replace of all: allocations refused from the Nth on") \
 X(REPLACE, "replace", 1, WPE_SEAM_ALWAYS, "the first edit over a selection: allocations refused from the Nth on") \
 X(COMMENT, "comment", 1, WPE_SEAM_ALWAYS, "the first comment command: allocations refused from the Nth on") \
 X(GRID, "grid", 0, WPE_SEAM_ALWAYS, "the Nth grid take that allocates, that one only") \
 X(PALETTE_IMAGE, "palette-image", 0, WPE_SEAM_CAIRO, "the Nth request for picture memory, that one only") \
 X(KEYQ, "keyq", 0, WPE_SEAM_WAYLAND, "the Nth growth of the Wayland key queue, and every one after it") \
 X(WAIT_BOX, "wait-box", 0, WPE_SEAM_ALWAYS, "the assistant's waiting box: every open is refused, as when no window or memory is there") \
 X(PAINT_REFUSE, "paint-refuse", 0, WPE_SEAM_ALWAYS, "the first N keeps of a paint for the key loop are refused, as when the queue is full") \
 X(VIEW_IN_WALK, "view-in-walk", 0, WPE_SEAM_ALWAYS, "the Nth view made while the layout walk runs, that one only, as when no memory is there") \
 X(HOST_ANNOUNCE, "host-announce", 0, WPE_SEAM_ALWAYS, "the hosted engine's edit list: allocations refused from the Nth announced edit on, as when no memory is there") \
 X(DIFF, "diff", 0, WPE_SEAM_ALWAYS, "the diff of a change (we_ai_diff.c): its allocations refused from the Nth of the run on, in every diff after it, as when no memory is there") \
 X(GIT_REFUSED, "git-refused", 1, WPE_SEAM_ALWAYS, "a question of the editor's git, N its number in tests/git_questions.py: from its k-th start on no start is made and it ends as a sandbox that would not start does") \
 X(GIT_UNANSWERED, "git-unanswered", 1, WPE_SEAM_ALWAYS, "a question of the editor's git, N its number in tests/git_questions.py: from its k-th start on no start is made and it ends as a git that gave neither answer does") \
 X(GIT_SANDBOX_REFUSED, "git-sandbox-refused", 1, WPE_SEAM_ALWAYS, "as git-refused, and the run remembers the refusal for its side of git as a real refusal makes it remember it") \
 X(DEAF_WAIT, "deaf-wait", 0, WPE_SEAM_ALWAYS, "the key loop's first turn waits in a loop that watches the display but never polls the end request's pipe, as a loop with a bug does: only the end's own deadline can end the editor")

/* WPE_TEST_FAULT_<ID>: the fault ids, from 0, in the table's order. */
#define WPE_TEST_FAULT_ENUM_ROW(id, name, entry, built, what) WPE_TEST_FAULT_##id,
typedef enum {
 WPE_TEST_FAULTS(WPE_TEST_FAULT_ENUM_ROW)
 WPE_TEST_FAULT_COUNT
} WpeTestFault;

/* Why a value was refused. */
typedef enum {
 WPE_TEST_PARSE_OK = 0,
 WPE_TEST_PARSE_EMPTY,           /* set to the empty string */
 WPE_TEST_PARSE_NO_COLON,        /* no ':' after the name */
 WPE_TEST_PARSE_UNKNOWN_NAME,    /* no row has this name */
 WPE_TEST_PARSE_NOT_BUILT,       /* a row of the table this build lacks */
 WPE_TEST_PARSE_BAD_COUNT,       /* the count is not a number in range */
 WPE_TEST_PARSE_ENTRY_NOT_TAKEN, /* '@' after a fault that takes none */
 WPE_TEST_PARSE_BAD_ENTRY,       /* the entry is not a number in range */
 WPE_TEST_PARSE_BAD_CRASH        /* XWPE_TEST_CRASH is not "1" */
} WpeTestFaultParse;

/* One fault as a test asked for it. */
typedef struct {
 WpeTestFault id;
 int count;   /* N */
 int entry;   /* k, 1 without "@k" */
} WpeTestFaultSpec;

/** Read the three variables once.  Return 0, or WPE_TEST_SEAMS_EXIT after it
    wrote the reason on stderr (@program names the editor in it); the caller
    leaves with that status. */
int  wpe_test_seams_begin(const char *program);

/** The same with the three values given (NULL for unset), for a unit test.
    Reads no environment.  Calling it again starts from a clean answer. */
int  wpe_test_seams_begin_from(const char *program, const char *guard,
                               const char *fault, const char *crash);

/** 1 when this run is a test run (the guard was on at begin). */
int  wpe_test_seams_on(void);

/** The count the test gave for this fault, or 0: guard off, variable unset,
    or another fault named. */
int  wpe_test_fault_count(WpeTestFault id);

/** The entry (@k) the test gave for this fault; 1 without one, 0 when the
    fault is not armed. */
int  wpe_test_fault_entry(WpeTestFault id);

/** 1 when the test asked the editor to crash itself.  Only the terminal
    backend honours it (the hook waits for a key in we_term.c); a graphical
    editor accepts the value and does nothing. */
int  wpe_test_crash_wanted(void);

/** The name of a fault, as the table writes it ("grid"), or "none" for an id
    out of range.  The buffer's trace lines print it byte for byte. */
const char *wpe_test_fault_name(WpeTestFault id);

/** The pure half of the reader: parse @text into @out, or say why not. */
WpeTestFaultParse wpe_test_fault_parse(const char *text, WpeTestFaultSpec *out);

/** The same for XWPE_TEST_CRASH: OK for "1", BAD_CRASH for anything else. */
WpeTestFaultParse wpe_test_crash_parse(const char *text);

/** Write the stderr line for a refused @variable with value @text into @buf
    (the one place the wording is written).  Return @buf. */
char *wpe_test_seams_reason_line(char *buf, size_t size, const char *program,
                                 const char *variable, const char *text,
                                 WpeTestFaultParse reason);

/** The lines a trace should carry for this run: the n-th line (from 0), or
    NULL after the last.  With the guard off they name each seam variable
    that was present and ignored; with it on they say the fault and the
    crash.  The caller writes them with the editor's one trace writer. */
const char *wpe_test_seams_note(int n);

#endif /* WE_TESTSEAM_H */
