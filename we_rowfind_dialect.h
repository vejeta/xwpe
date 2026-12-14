/* we_rowfind_dialect.h -- the expression Find is typed in, said in PCRE2's
 * syntax.
 *
 * The editor documents one dialect: the extended expression, with `\b \B \w
 * \W \s \S \< \>`, the back-references `\1` to `\9`, and `\d \D \t \x{..}`.
 * PCRE2 reads a different language (lazy and possessive repeats, `(?i)`,
 * `\K`, `\Q..\E`, named groups) and gives several of the same characters
 * another meaning.  This file is the one place that says what a typed text
 * means and writes it for PCRE2, so nobody can type Perl by accident and no
 * text is read one way by the editor and another way by the engine.
 *
 * The rule: a text means what glibc 2.43 reads under C.UTF-8 with
 * REG_EXTENDED, except the four decided differences: the first alternative
 * that matches is taken (not the longest), `\d \D \t \x{..}` exist on every
 * system, `(?i)` and the other `(?` forms are refused, and a hyphen after a
 * range is a hyphen.
 *
 * Text in, text out: no call of an engine, no locale, no allocation.  Each
 * function returns NULL when it has written its output, or a sentence that
 * Find says to the user; the output is then not to be used.  The sentences
 * are shorter than WPE_DIALECT_SENTENCE_COLUMNS columns and name only what
 * the user typed.
 *
 * Two steps, in this order:
 *  1. wpe_rowfind_name_characters: an escape that names a character becomes
 *     the character, before the owner folds the text for Case sensitive off,
 *     so `\x{41}` is found as "a" when case does not matter.
 *  2. wpe_rowfind_say_pcre2: the rest, after the fold, written for PCRE2
 *     (UTF, Unicode properties, dot matches a line break, `$` only at the
 *     very end).
 */
#ifndef WE_ROWFIND_DIALECT_H
#define WE_ROWFIND_DIALECT_H

#include <stddef.h>

/* Every sentence Find says is shorter than this many columns. */
#define WPE_DIALECT_SENTENCE_COLUMNS 70

/* The words.  S1 and S1b are said by the owner's budget of work and memory;
   they are kept here so every sentence of the search has one home. */
#define WPE_DIALECT_S1 "this expression needs too many steps on this line: search stopped"
#define WPE_DIALECT_S1B "this expression needs too much memory on this line: search stopped"
#define WPE_DIALECT_S2 "[=ab=] and [.ab.] take one character: refused"
#define WPE_DIALECT_S2B "a class or [=x=] cannot be the end of a range: refused"
#define WPE_DIALECT_S3 "* + ? or {n} needs something before it to repeat: refused"
#define WPE_DIALECT_S4 "{ without its }: type \\{ to find the character"
#define WPE_DIALECT_S5 "{m,n} takes numbers up to 32767, lower first: refused"
#define WPE_DIALECT_S6 "\\1 to \\9 needs its group closed before it: refused"
#define WPE_DIALECT_S7 "[:name:] must be one of the twelve POSIX classes: refused"
#define WPE_DIALECT_S8 "\\x needs {hex digits}, as in \\x{41}: refused"
#define WPE_DIALECT_S9 "\\x{...} must be a character: up to 10FFFF, no D800-DFFF"
#define WPE_DIALECT_S10 "(?i) is not supported: use the Case sensitive option"
#define WPE_DIALECT_S11 "(?...) is not supported: a group is ( ), a plain ( is \\("
/* Not in the table of the design: the output buffer or the nesting of groups
   is past what one search can take. */
#define WPE_DIALECT_S12 "this expression is too long to search for: refused"
#define WPE_DIALECT_S13 "groups are nested too deep: refused"

/* A group may hold this many more groups; PCRE2 refuses sooner, in its words
   (250), so this only keeps the translator from running out of stack. */
#define WPE_DIALECT_NEST_MAX 4096

/** The output buffer that always suffices for an input of @len bytes. */
#define WPE_DIALECT_OUT_SIZE(len) ((size_t)(len) * 64 + 64)

/* Flag of wpe_rowfind_say_pcre2_flags: do not write the callouts of the work
   budget (the unit test pins the translation without them). */
#define WPE_DIALECT_NO_CALLOUTS 1

/**
 * wpe_rowfind_name_characters - Step 1: write the characters an escape names.
 * @ere: the text as typed.
 * @out: receives the text, a C string.
 * @cap: bytes in @out.
 *
 * `\x{41}` becomes A, `\x{2A}` becomes `\*`, `\K` becomes K, `\0` becomes 0.
 * Run it before the fold: the character it writes is then folded like any
 * letter typed, so with Case sensitive off `\x{41}` finds "a".  Inside a
 * bracket a backslash is a plain character and nothing changes.
 * Return: NULL when done, else the sentence (`\x` without {hex digits}, a
 * scalar that is no character, an output that does not fit).
 */
const char *wpe_rowfind_name_characters(const char *ere, char *out, size_t cap);

/**
 * wpe_rowfind_say_pcre2 - Step 2: write the typed text in PCRE2's syntax.
 * @ere: the text as typed, after step 1 and the fold.
 * @out: receives the text, a C string.
 * @cap: bytes in @out; WPE_DIALECT_OUT_SIZE of the input always suffices.
 *
 * Writes the callouts of the work budget where the text repeats or groups
 * (and nowhere else).  PCRE2 itself refuses a few typed texts, in its own
 * words, because the text written for it keeps what is wrong: a missing `]`
 * or `)`, a trailing backslash, a range out of order, a text too large.
 * Return: NULL when done, else the sentence.
 */
const char *wpe_rowfind_say_pcre2(const char *ere, char *out, size_t cap);

/** wpe_rowfind_say_pcre2_flags - As wpe_rowfind_say_pcre2, with WPE_DIALECT_* flags. */
const char *wpe_rowfind_say_pcre2_flags(const char *ere, char *out, size_t cap, unsigned flags);

#endif /* WE_ROWFIND_DIALECT_H */
