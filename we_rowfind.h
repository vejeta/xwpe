/* we_rowfind.h -- the one owner of a search over a row.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   Find, Replace, Change All and Grep ask this owner where the Find text
   occurs on a row; none of them runs a regular expression engine or decides
   what a word, a character, a case or an empty hit is.  The owner needs
   only libc and the UTF-8 rule of we_utf8.h, so its C test links it alone.

   Where the C library has no REG_STARTEND (musl) the engine matches a copy
   of the row from where each call starts, and some engines that have it
   (macOS) lose the text before the start as well.  A \b, \B, \< or \> at a
   start would then read as the start of the text, so the owner
   hands such an engine that character itself (see
   WPE_ROWFIND_START_CONTEXT below): the answer at a start is the answer the
   engine gives reading the row from its first column. */

#ifndef WE_ROWFIND_H
#define WE_ROWFIND_H

#include "edit.h"

/* The engine runs REG_STARTEND (the row, whole, with the range to look in)
   where the C library has it.  WPE_ROWFIND_NO_STARTEND forces the copy path
   that a C library without it (musl) needs, so the test can build it. */
#if defined(HAVE_DECL_REG_STARTEND) && HAVE_DECL_REG_STARTEND && \
    !defined(WPE_ROWFIND_NO_STARTEND)
#define WPE_ROWFIND_STARTEND 1
#endif

/* Whether the engine, called at a start inside the row, still sees the text
   before it (so a \b at the start is judged by the character beside it): 1
   only where configure measured it with REG_STARTEND
   (WPE_HAS_REGEX_START_CONTEXT) and this build uses REG_STARTEND.  Where it
   is 0 the owner reads one character before each start with a second
   expression, so the answer is the same on every system.  The owner and its
   test read this one decision and never the WPE_HAS_ name.
   WPE_ROWFIND_NO_START_CONTEXT forces 0, so a test can build the engine that
   takes a start for the beginning on a system whose engine is not that.
   WPE_ROWFIND_ENGINE_START_CONTEXT is the measure alone, whatever is forced:
   what the C library's own engine does, for a test whose reference asks it. */
#if WPE_HAS_REGEX_START_CONTEXT
#define WPE_ROWFIND_ENGINE_START_CONTEXT 1
#else
#define WPE_ROWFIND_ENGINE_START_CONTEXT 0
#endif
#if WPE_ROWFIND_ENGINE_START_CONTEXT && defined(WPE_ROWFIND_STARTEND) && \
    !defined(WPE_ROWFIND_NO_START_CONTEXT)
#define WPE_ROWFIND_START_CONTEXT 1
#else
#define WPE_ROWFIND_START_CONTEXT 0
#endif

/** A hit on a row: byte columns of the row, both on a character start or at
 *  the row's length.  eo == so is a zero-width hit: a position. */
typedef struct {
 int so;
 int eo;
} WpeRowHit;

/* Whether the owner can run the engine under a UTF-8 ctype of its own
   (newlocale and uselocale, POSIX 2008; NetBSD has no uselocale).  0 or 1.
   The owner and its test read this one decision and never the HAVE_ names.
   WPE_ROWFIND_NO_LOCALES forces 0, so a test can build the NetBSD
   configuration on a system that has both calls. */
#if defined(HAVE_NEWLOCALE) && defined(HAVE_USELOCALE) && !defined(WPE_ROWFIND_NO_LOCALES)
#define WPE_ROWFIND_HAS_LOCALES 1
#else
#define WPE_ROWFIND_HAS_LOCALES 0
#endif

/* Whether this system's regular expression engine survives a word-boundary
   escape (\b \B \< \>) beside an alternation (WPE_HAS_REGEX_SAFE_BOUNDARY_GROUP)
   and beside anything at all (WPE_HAS_REGEX_SAFE_BOUNDARY), as configure
   measured by running the shapes in a child: NetBSD 10's faults in mbrtowc on
   `\B(a|b)[ab]` over a row with a multibyte character.  Where the engine is
   not safe the owner refuses the expression and says so, so Find never hands
   it to the engine.  WPE_ROWFIND_UNSAFE_BOUNDARY_GROUP and
   WPE_ROWFIND_UNSAFE_BOUNDARY force the refusal (the second forces both, as
   a failed control of the probe does), so a test can build it on a system
   whose engine is safe.  The owner and its test read these two
   decisions and never the WPE_HAS_ names. */
#if WPE_HAS_REGEX_SAFE_BOUNDARY_GROUP && !defined(WPE_ROWFIND_UNSAFE_BOUNDARY_GROUP) && \
    !defined(WPE_ROWFIND_UNSAFE_BOUNDARY)
#define WPE_ROWFIND_BOUNDARY_GROUP_SAFE 1
#else
#define WPE_ROWFIND_BOUNDARY_GROUP_SAFE 0
#endif
#if WPE_HAS_REGEX_SAFE_BOUNDARY && !defined(WPE_ROWFIND_UNSAFE_BOUNDARY)
#define WPE_ROWFIND_BOUNDARY_SAFE 1
#else
#define WPE_ROWFIND_BOUNDARY_SAFE 0
#endif

/* Whether this system's engine does a back-reference (\1 to \9) in an
   extended expression, as configure measured by matching `(a)(b)\2` against
   "abb".  FreeBSD's and OpenBSD's engines read the `\2` as something else and
   find nothing; their basic expressions do back-references, but a Find text
   is an extended one, so the owner refuses the text and says so.
   WPE_ROWFIND_NO_BACKREF forces the refusal, so a test can build it on a
   system whose engine does them.  The owner and its test read this decision
   and never the WPE_HAS_ name. */
#if WPE_HAS_REGEX_ERE_BACKREF && !defined(WPE_ROWFIND_NO_BACKREF)
#define WPE_ROWFIND_BACKREF_SAFE 1
#else
#define WPE_ROWFIND_BACKREF_SAFE 0
#endif

/* Whether this system's engine understands the class escapes \w \W \s \S
   (WPE_ROWFIND_CLASS_ESCAPES_OK) and the word-boundary escapes \b \B
   (WPE_ROWFIND_BOUND_ESCAPES_OK), as configure measured.  FreeBSD's refuses
   all of them and OpenBSD's takes each for its letter.  Where the classes are
   missing the owner says them as POSIX brackets (wpe_rowfind_ere_expand_classes);
   where \b \B are missing Find refuses the text with a sentence.
   WPE_ROWFIND_NO_CLASS_ESCAPES and WPE_ROWFIND_NO_BOUND_ESCAPES force the
   missing case, so a test can build it on a system that has the escapes.  The
   owner and its test read these two decisions and never the WPE_HAS_ names. */
#if WPE_HAS_REGEX_CLASS_ESCAPES && !defined(WPE_ROWFIND_NO_CLASS_ESCAPES)
#define WPE_ROWFIND_CLASS_ESCAPES_OK 1
#else
#define WPE_ROWFIND_CLASS_ESCAPES_OK 0
#endif
#if WPE_HAS_REGEX_BOUND_ESCAPES && !defined(WPE_ROWFIND_NO_BOUND_ESCAPES)
#define WPE_ROWFIND_BOUND_ESCAPES_OK 1
#else
#define WPE_ROWFIND_BOUND_ESCAPES_OK 0
#endif

/* The engine never sees a byte that is not UTF-8.  A glyph the editor shows
   as no character (a stray byte, a bad-scalar sequence: we_utf8.h,
   e_utf8_glyph_at) is handed to the engine as a code point of its own in the
   last private-use plane, one character to the engine as it is one glyph on
   the screen, the same on every system.  A stray byte b (0x80 to 0xFF) is
   BASE + b, U+10FE80 to U+10FEFF; the sequences of the right shape that are
   no scalar (an overlong form, a surrogate, a lead above F4) are all
   BAD_GLYPH, U+10FE7F, so a Find text that holds one finds any other.  The
   range stays clear of the plane's last code points (U+10FFFE and U+10FFFF
   are noncharacters, and the end of some engines' range).  A file that holds
   these code points itself reads the same as the byte it stands for. */
#define WPE_ROWFIND_STANDIN_BASE      0x10FE00
#define WPE_ROWFIND_STANDIN_BAD_GLYPH 0x10FE7F

/* What wpe_rowfind_refuses answers: 0 the text may go to the engine. */
#define WPE_ROWFIND_REFUSES_GROUP  1   /* an escape beside an alternation */
#define WPE_ROWFIND_REFUSES_ESCAPE 2   /* any word-boundary escape */
#define WPE_ROWFIND_REFUSES_BACKREF 3  /* \1 to \9 where the engine does not do them */
#define WPE_ROWFIND_REFUSES_NOBOUND 4  /* \b or \B where the engine has neither and no word edge is safe */
#define WPE_ROWFIND_REFUSES_NOEDGE  5  /* \b or \B where the word edges cannot say this text */

/* The most characters the owner adds to one bracket of a Find text when Case
   sensitive is off (the folds of its members that the bracket does not name).
   More than this and Find refuses the text with a sentence, the same on every
   system, instead of handing the engine a bracket it may not take.

   Where the number comes from is the least engine the owner works on: Apple's
   regcomp takes 1024 items in a bracket (measured: 1023 characters and a
   class compile, 1024 and a class do not).  A Find text is at most 128 bytes,
   so it types at most 128 members, and the owner adds one class: 768 + 128 +
   1 = 897 stays under 1024.  What a real text needs is far less: the
   largest list measured is 480 (`[A-Z]` and the range of the accented Latin
   capitals under the collation order of glibc's UTF-8 locales);
   `[[:upper:]]` needs none.  A test build lowers
   the number to run the refusal without a text of 768 members. */
#ifdef WPE_ROWFIND_TEST_BRACKET_LISTED_MAX
#define WPE_ROWFIND_BRACKET_LISTED_MAX WPE_ROWFIND_TEST_BRACKET_LISTED_MAX
#else
#define WPE_ROWFIND_BRACKET_LISTED_MAX 768
#endif

/* The option bits of FIND.sw that decide how a search is compiled. */
#define FIND_CASE_SENSITIVE 128
#define FIND_WHOLE_WORDS     64
#define FIND_REGULAR         32
#define FIND_COMPILE_BITS (FIND_CASE_SENSITIVE | FIND_WHOLE_WORDS | FIND_REGULAR)

/** WPE_ROWFIND_CFLAGS - The regcomp flags the owner compiles a search with.
 * @bits: FIND.sw (only the compile bits are read).
 *
 * The engine never folds case: Find with Case sensitive off writes the fold
 * of every character into the Find text and the row it reads (we_rowfind.c),
 * so the flags do not depend on the case bit.  A regular expression gets the
 * library's flag for the word escapes where configure names one (REG_GNU on
 * NetBSD, REG_ENHANCED on macOS).  The owner compiles with this and so does
 * anything that must compile the same search, so that a test's reference
 * cannot drift from what Find runs.  Needs <regex.h> and config.h. */
#define WPE_ROWFIND_CFLAGS(bits) \
 (REG_EXTENDED | (((bits) & FIND_REGULAR) ? WPE_REGEX_WORD_ESCAPES : 0))

/* What a row is in its line (a line longer than Max. Columns is several
   rows, and ^ and $ belong to the line, not to the row). */
#define WPE_ROW_STARTS_LINE  1u   /* the first row, or the row before ends with a line break */
#define WPE_ROW_ENDS_LINE    2u   /* the row ends with a line break, or is the last row */

/* How the search runs. */
#define WPE_ROWFIND_BACKWARD   4u /* the hit that starts last, with eo <= to */
#define WPE_ROWFIND_AFTER_HIT  8u /* the search goes on from a hit: no zero-width hit where it starts */

/* The caller's contract for @row: the byte at row[row_len] must exist and be
   readable.  The C library's engine may look at the byte behind the range it
   is given (NetBSD 10 does), and the owner never reads past it.  The editor's
   rows have one (the line break after them), Grep's line buffer a zero. */
int wpe_rowfind_row(const FIND *fd, const unsigned char *row, int row_len,
                    unsigned kind, int from, int to, unsigned how,
                    WpeRowHit *hit);
const char *wpe_rowfind_error(void);

/* Would the owner refuse this Find text for the engine's measured safety?
   0, WPE_ROWFIND_REFUSES_GROUP or WPE_ROWFIND_REFUSES_ESCAPE.  The test's
   reference asks the same function, so it cannot restate the rule.  The
   second form takes the two decisions, for a test that checks the rule on a
   system where both are safe. */
int wpe_rowfind_refuses(const char *text, unsigned sw);
int wpe_rowfind_refuses_when(const char *text, unsigned sw, int group_safe, int boundary_safe);
int wpe_rowfind_refuses_backref_when(const char *text, unsigned sw, int backref_safe);

/* The basic expression that means what an extended one does, for the engines
   that do back-references only in a basic one.  0 done; the refused code when
   a basic expression cannot say it; -1 when @out is too small. */
int wpe_rowfind_refuses_nobound_when(const char *text, unsigned sw, int bound_ok, int edges_ok);

/* The extended expression with \b and \B said as the word edges \< and \>,
   where that means exactly the same.  0 done, WPE_ROWFIND_ERE_TO_BRE_REFUSED
   when no word edge says it, -1 when @out is too small. */
int wpe_rowfind_ere_b_to_edges(const char *ere, char *out, size_t cap);

/* The extended expression with \w \W \s \S said as POSIX brackets, for the
   engines that lack those escapes.  0 done, -1 when @out is too small. */
int wpe_rowfind_ere_expand_classes(const char *ere, char *out, size_t cap);
#define WPE_ROWFIND_ERE_TO_BRE_REFUSED 1
int wpe_rowfind_ere_to_bre(const char *ere, char *out, size_t cap);
void wpe_rowfind_release(void);

/** wpe_rowfind_context_builds - How many second expressions (the ones that
 * give the engine the character before a start) the owner has compiled since
 * the process began.
 *
 * Find on a system whose engine keeps the text before a start never compiles
 * one, and a Find text with no word-boundary escape never does either; the
 * test reads this to show that the fast path stayed the fast path. */
int wpe_rowfind_context_builds(void);

/** wpe_rowfind_engine_pattern - The text the engine is compiled from for the
 * Find text of @fd (escaped, with its stand-ins and, with Case sensitive off,
 * its fold), or NULL when the text is refused or does not compile.  Read only,
 * for the test's reference, so that it reads the pattern the owner made; the
 * text is valid until the next call of the owner. */
const char *wpe_rowfind_engine_pattern(const FIND *fd);

/* Where the last search left the cursor, so that the next one knows it goes
   on from a hit (zero-width hits are found once per place). */
void wpe_rowfind_text_place(int *y, int *x, int row_len, unsigned kind);
void wpe_rowfind_note_resume(int y, int x, int backward);
int  wpe_rowfind_resumes_at(int y, int x, int backward);
void wpe_rowfind_forget_resume(void);

#endif
