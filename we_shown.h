/* we_shown.h -- the one rule for how a character of an untrusted text is
   shown on a screen that must not be sent a control.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   A file name, a command or a line a hook wrote can hold a control byte, a
   stray byte or a character that reorders the text around it.  Each owner
   that draws such a text asks here what one unit of it becomes: the glyph
   itself, or an escape that no terminal acts on, with the cells it takes.
   The functions are static inline, so a unit test links nothing more than
   this header and we_utf8.h. */

#ifndef WE_SHOWN_H
#define WE_SHOWN_H

#include <langinfo.h>
#include <stdio.h>
#include <string.h>

/* we_utf8.h is included after the two predicates below, which it asks to
   tell a mark from a character that must stay a cell of its own; the include
   guards make either header first work.  What a unit is, and the room its
   shown text needs, stand after that include: a unit of a drawn text is a
   cluster, so its room is the cluster owner's. */

#define WPE_SHOWN_BLANK      0x20
#define WPE_SHOWN_DEL        0x7f
#define WPE_SHOWN_ASCII_END  0x80
#define WPE_SHOWN_CTRL_FLIP  0x40
#define WPE_SHOWN_C1_FIRST   0x80
#define WPE_SHOWN_C1_LAST    0x9f
#define WPE_SHOWN_HEX_SHIFT  4
#define WPE_SHOWN_HEX_MASK   0xf
#define WPE_SHOWN_HEX_DIGITS "0123456789abcdef"
#define WPE_SHOWN_CTRL_CELLS 2
#define WPE_SHOWN_HEX_CELLS  4
#define WPE_SHOWN_UNI_CELLS  6
#define WPE_SHOWN_UNI_DIGITS 4

/* What a unit is: a character drawn as it is, a tab (shown ^I here, and
   left to the caller, whose tab stops mean something or nothing), or an
   escape written in its place. */
typedef enum { WPE_SHOWN_GLYPH, WPE_SHOWN_TAB, WPE_SHOWN_ESCAPE } WpeShownKind;

/* The characters that reorder the text around them: the bidirectional
   embeddings and overrides (LRE, RLE, PDF, LRO, RLO), the isolates (LRI, RLI,
   FSI, PDI), the marks LRM, RLM and the Arabic letter mark; and the byte
   order mark, which hides where a name starts. */
#define WPE_SHOWN_EMBED_FIRST   0x202aUL
#define WPE_SHOWN_EMBED_LAST    0x202eUL
#define WPE_SHOWN_ISOLATE_FIRST 0x2066UL
#define WPE_SHOWN_ISOLATE_LAST  0x2069UL
#define WPE_SHOWN_LRM           0x200eUL
#define WPE_SHOWN_RLM           0x200fUL
#define WPE_SHOWN_ALM           0x061cUL
#define WPE_SHOWN_BOM           0xfeffUL

/**
 * wpe_shown_is_format_char - Is a code point one that reorders or hides text?
 * @cp: the code point.
 *
 * The bidirectional embeddings, overrides and isolates and the direction
 * marks make a name or a command read in another order than it is; the byte
 * order mark hides where a name starts.  Only those are written out.  The
 * zero-width joiner and non-joiner stay as they are: emoji sequences,
 * Persian and Indic words need them to read right, as every terminal and
 * editor shows them.  Combining marks are not in the set either: macOS
 * stores an accented letter as a letter and a mark, and escaping the mark
 * would garble ordinary names.
 * Return: 1 for such a character.
 */
static inline int wpe_shown_is_format_char(unsigned long cp)
{
 if (cp >= WPE_SHOWN_EMBED_FIRST && cp <= WPE_SHOWN_EMBED_LAST) return 1;
 if (cp >= WPE_SHOWN_ISOLATE_FIRST && cp <= WPE_SHOWN_ISOLATE_LAST) return 1;
 if (cp == WPE_SHOWN_LRM || cp == WPE_SHOWN_RLM) return 1;
 if (cp == WPE_SHOWN_ALM || cp == WPE_SHOWN_BOM) return 1;
 return 0;
}

/* The invisible characters that join nothing: the zero-width space; the word
   joiner, the invisible operators and the deprecated symmetric swapping and
   digit shape controls (U+2060 to U+206F, the isolates among them reorder
   text and are format characters first); the Mongolian free variation
   selectors and vowel separator (U+180B to U+180E); the Hangul fillers; the
   shorthand and musical format controls; and the language tag.  Apart from
   the Mongolian selectors, these are every character glibc gives width 0
   that Unicode's grapheme rules (UAX #29) do not let join the character
   before it. */
#define WPE_SHOWN_ZWSP          0x200bUL
#define WPE_SHOWN_INVISIBLE_FIRST 0x2060UL
#define WPE_SHOWN_INVISIBLE_LAST  0x206fUL
#define WPE_SHOWN_MONGOLIAN_FIRST 0x180bUL
#define WPE_SHOWN_MONGOLIAN_LAST  0x180eUL
#define WPE_SHOWN_HANGUL_FILLER   0x3164UL
#define WPE_SHOWN_HALFWIDTH_HANGUL_FILLER 0xffa0UL
#define WPE_SHOWN_SHORTHAND_FIRST 0x1bca0UL
#define WPE_SHOWN_SHORTHAND_LAST  0x1bca3UL
#define WPE_SHOWN_MUSIC_FIRST     0x1d173UL
#define WPE_SHOWN_MUSIC_LAST      0x1d17aUL
#define WPE_SHOWN_LANGUAGE_TAG    0xe0001UL

/**
 * wpe_shown_is_invisible_char - Is a code point an invisible character that
 * is not a mark of the letter before it?
 * @cp: the code point.
 *
 * libc gives these width 0, as it does an accent, so width alone cannot tell
 * them apart.  A zero-width space in source code that joined the letter before
 * it could no longer be seen, stepped onto or deleted alone, so it keeps a
 * cell of its own, as it does today; so does a Hangul filler, which looks
 * like nothing and would hide inside a name.  The joiner, the non-joiner, the
 * variation selectors and the emoji tags are not in the set: they belong to
 * the letter before them, as in emoji and Indic words.  The cluster rule in
 * we_utf8.h asks here.
 * Return: 1 for such a character.
 */
static inline int wpe_shown_is_invisible_char(unsigned long cp)
{
 if (cp == WPE_SHOWN_ZWSP) return 1;
 if (cp >= WPE_SHOWN_INVISIBLE_FIRST && cp <= WPE_SHOWN_INVISIBLE_LAST) return 1;
 if (cp >= WPE_SHOWN_MONGOLIAN_FIRST && cp <= WPE_SHOWN_MONGOLIAN_LAST) return 1;
 if (cp == WPE_SHOWN_HANGUL_FILLER || cp == WPE_SHOWN_HALFWIDTH_HANGUL_FILLER) return 1;
 if (cp >= WPE_SHOWN_SHORTHAND_FIRST && cp <= WPE_SHOWN_SHORTHAND_LAST) return 1;
 if (cp >= WPE_SHOWN_MUSIC_FIRST && cp <= WPE_SHOWN_MUSIC_LAST) return 1;
 if (cp == WPE_SHOWN_LANGUAGE_TAG) return 1;
 return 0;
}

/* The one cell a screen shows for a character of that set: the replacement
   character, which every terminal and every font draws. */
#define WPE_SHOWN_CELL_STAND_IN 0xfffd

/**
 * wpe_shown_cell_char - What a screen cell holds for a character of a text.
 * @cp: the character to draw, or a frame or scroll bar code.
 *
 * A text that holds a right-to-left override (or any other character
 * wpe_shown_is_format_char names) must not reach a terminal or a font
 * shaper as itself: it has no width, and a screen that applies the
 * bidirectional rule would show the text after it in another order than
 * the file holds it.  The cell takes the replacement character instead, one
 * column wide, so the user sees where the character is and the cursor steps
 * over it as over any other.  The file keeps its bytes; only the cell
 * differs.
 * Return: @cp, or WPE_SHOWN_CELL_STAND_IN for such a character.
 */
static inline int wpe_shown_cell_char(int cp)
{
 if (cp > 0 && wpe_shown_is_format_char((unsigned long)cp))
  return WPE_SHOWN_CELL_STAND_IN;
 return cp;
}

/**
 * wpe_shown_locale_is_utf8 - Does the screen take characters as UTF-8?
 *
 * Decided from the codeset of the locale the editor runs in (setlocale ran
 * at start): UTF-8 there means a character past ASCII is drawn as itself;
 * anything else (the C locale, ISO-8859-*, a serial console) gets an ASCII
 * stand-in.  The terminal's chrome and every text that picks a stand-in ask
 * here, so the two never disagree.
 * Return: 1 for a UTF-8 codeset.
 */
static inline int wpe_shown_locale_is_utf8(void)
{
 const char *cs = nl_langinfo(CODESET);

 return cs != NULL &&
        (strstr(cs, "UTF-8") || strstr(cs, "UTF8") || strstr(cs, "utf8"));
}

/** shown_put_hex - Write @c as \xnn (lower-case) at @dst: four characters. */
static inline int shown_put_hex(char *dst, unsigned char c)
{
 dst[0] = '\\';
 dst[1] = 'x';
 dst[2] = WPE_SHOWN_HEX_DIGITS[(c >> WPE_SHOWN_HEX_SHIFT) & WPE_SHOWN_HEX_MASK];
 dst[3] = WPE_SHOWN_HEX_DIGITS[c & WPE_SHOWN_HEX_MASK];
 return WPE_SHOWN_HEX_CELLS;
}

#include "we_utf8.h"

#endif   /* WE_SHOWN_H: the predicates we_utf8.h asks for are defined. */

/* A unit of a shown text is a cluster: a letter with the marks typed after
   it, or the escape that stands for a byte no terminal should be sent.  The
   cluster rule asks the predicates above, so what a unit is, and the units
   themselves, are defined once we_utf8.h is complete.  we_utf8.h includes
   this file again at its own end, with WE_UTF8_CLUSTER_READY set, so
   whichever of the two headers a file includes first, a unit is there once. */
#if defined(WE_UTF8_CLUSTER_READY) && !defined(WE_SHOWN_UNITS)
#define WE_SHOWN_UNITS

/* The bytes a reader of one unit may take from a text: a letter and the
   marks the grid keeps, each at most E_UTF8_MAX_BYTES.  A reader stops at
   the first code point that is no mark, and a text ends in a NUL byte that
   is none, so a caller with such a text may pass this whole room. */
#define WPE_SHOWN_UNIT_READ  E_CLUSTER_MAX_BYTES

/* The room one unit's shown text needs: a cluster as the text holds it, or
   an escape (a C1 control is two bytes written \xnn each, eight
   characters). */
#define WPE_SHOWN_UNIT_MAX   E_CLUSTER_MAX_BYTES

/* What a unit of a text is: a character drawn as it is, a tab (shown ^I
   here, and left to the caller, whose tab stops mean something or nothing),
   or an escape written in its place.  @bytes are the bytes of the text the
   unit reads: one code point for wpe_shown_unit, a letter with its marks
   for wpe_shown_cluster. */
typedef struct {
 WpeShownKind kind;
 int  bytes;                      /* read from the input */
 int  cells;                      /* the shown form's cells */
 int  len;                        /* bytes of @text */
 char text[WPE_SHOWN_UNIT_MAX];   /* the glyph itself, ^X, \xnn or \uNNNN */
} WpeShownUnit;

/** shown_unit_control - A control byte is ^X, DEL is ^?, a tab is ^I. */
static inline WpeShownUnit shown_unit_control(unsigned char c)
{
 WpeShownUnit u;

 u.kind = c == '\t' ? WPE_SHOWN_TAB : WPE_SHOWN_ESCAPE;
 u.bytes = 1;
 u.cells = WPE_SHOWN_CTRL_CELLS;
 u.len = WPE_SHOWN_CTRL_CELLS;
 u.text[0] = '^';
 u.text[1] = c == WPE_SHOWN_DEL ? '?' : (char)(c + WPE_SHOWN_CTRL_FLIP);
 return u;
}

/** shown_unit_hex - @count bytes from @s, each written \xnn. */
static inline WpeShownUnit shown_unit_hex(const unsigned char *s, int count)
{
 WpeShownUnit u;
 int i;

 u.kind = WPE_SHOWN_ESCAPE;
 u.bytes = count;
 u.len = 0;
 for (i = 0; i < count; i++)
  u.len += shown_put_hex(u.text + u.len, s[i]);
 u.cells = u.len;
 return u;
}

/** shown_unit_format - A character that reorders or hides text, \uNNNN. */
static inline WpeShownUnit shown_unit_format(unsigned long cp, int bytes)
{
 WpeShownUnit u;
 int i;

 u.kind = WPE_SHOWN_ESCAPE;
 u.bytes = bytes;
 u.cells = WPE_SHOWN_UNI_CELLS;
 u.len = WPE_SHOWN_UNI_CELLS;
 u.text[0] = '\\';
 u.text[1] = 'u';
 for (i = 0; i < WPE_SHOWN_UNI_DIGITS; i++)
  u.text[WPE_SHOWN_UNI_CELLS - 1 - i] =
   WPE_SHOWN_HEX_DIGITS[(cp >> (i * WPE_SHOWN_HEX_SHIFT)) & WPE_SHOWN_HEX_MASK];
 return u;
}

/**
 * shown_unit_glyph - A character that is drawn as it is.
 * @s: its first byte; @bytes: the bytes of the text it reads; @drawn: the
 * first of them that are drawn, at most WPE_SHOWN_UNIT_MAX; @cells: its cells.
 */
static inline WpeShownUnit shown_unit_glyph(const unsigned char *s, int bytes,
                                            int drawn, int cells)
{
 WpeShownUnit u;

 u.kind = WPE_SHOWN_GLYPH;
 u.bytes = bytes;
 u.cells = cells;
 u.len = drawn;
 memcpy(u.text, s, (size_t)drawn);
 return u;
}

/**
 * shown_unit_letter - A letter drawn as it is: with its marks for a reader
 * that takes clusters (@marks non-zero), or its first @first bytes alone.
 *
 * What the user gets: a letter with more accents than a cell draws is read
 * whole, so the next unit starts after its last accent, but only the accents
 * drawn are held, so a pile of them never runs past the unit.
 */
static inline WpeShownUnit shown_unit_letter(const unsigned char *s,
                                             const EUtf8Cluster *c, int marks,
                                             int first, int cells)
{
 if (!marks)
  return shown_unit_glyph(s, first, first, cells);
 return shown_unit_glyph(s, c->bytes, c->drawn_bytes, cells);
}

/**
 * shown_unit_of - The shown form of the cluster @c that starts at @s.
 * @marks: non-zero to take the whole cluster, zero for its first code point.
 *
 * The classification of one character, whichever reader asked: what is
 * copied is what was classified here, so a name a user did not write never
 * reaches the screen as a control.
 */
static inline WpeShownUnit shown_unit_of(const unsigned char *s,
                                         const EUtf8Cluster *c, int marks)
{
 int cp = c->base;
 int n = c->base_bytes;

 if (s[0] < WPE_SHOWN_BLANK || s[0] == WPE_SHOWN_DEL)
  return shown_unit_control(s[0]);
 if (s[0] < WPE_SHOWN_ASCII_END)
  return shown_unit_letter(s, c, marks, 1, c->cols);
 if (n < 2 || cp == 0)
  return shown_unit_hex(s, 1);
 if (cp >= WPE_SHOWN_C1_FIRST && cp <= WPE_SHOWN_C1_LAST)
  return shown_unit_hex(s, n);
 if (wpe_shown_is_format_char((unsigned long)cp))
  return shown_unit_format((unsigned long)cp, n);
 return shown_unit_letter(s, c, marks, n, c->cols);
}

/**
 * wpe_shown_unit - The unit of ONE code point that starts at @s: that
 * character, or the one escape that stands for a byte or a character no
 * terminal should be sent.
 * @s: the first byte; @avail: the bytes that may be read.
 *
 * A control byte is ^X (DEL ^?, a tab ^I and kind WPE_SHOWN_TAB); a byte
 * that is no character, a cut or overlong sequence, a surrogate and a C1
 * control (U+0080..U+009F) are written \xnn per byte, lower-case; a
 * character that reorders or hides text is written \uNNNN.  A combining mark
 * is a glyph.  The cells are what the shown form takes when drawn, so what
 * is counted is what is written.
 *
 * A reader that lays a text out or draws it asks wpe_shown_cluster instead,
 * which takes a letter's marks with it; this one is for the readers that
 * answer for one code point at a time: the wire's text and a command a user
 * is asked to approve.
 * Return: the unit.
 */
static inline WpeShownUnit wpe_shown_unit(const unsigned char *s, int avail)
{
 EUtf8Cluster c;

 (void)e_utf8_letter_at(s, avail, &c);
 return shown_unit_of(s, &c, 0);
}

/**
 * wpe_shown_cluster - The unit a text is counted and drawn in: a letter with
 * the marks that belong to it, or the one escape that stands for a byte or a
 * character no terminal should be sent.
 * @s: the first byte; @avail: the bytes that may be read, WPE_SHOWN_UNIT_READ
 * for a text that ends in a NUL byte.
 *
 * What the user gets: an accent typed after a letter takes no cell of its
 * own, so a title, a caption, a message and a file name are as wide as they
 * look and are cut between letters, never between a letter and its accent.
 * The classification is wpe_shown_unit's, and a mark with no letter before it
 * is one unit on a blank, as the cell that holds it reads.
 * Return: the unit; @bytes are the bytes of the text it read.
 */
static inline WpeShownUnit wpe_shown_cluster(const unsigned char *s, int avail)
{
 EUtf8Cluster c;

 (void)e_utf8_cluster_at(s, avail, &c);
 return shown_unit_of(s, &c, 1);
}

/**
 * wpe_shown_copy - Copy a text that is not ours into @out, safe to show.
 * @out: receives it, ended by a NUL byte; @n: its size; @text: the text.
 *
 * What the user gets: the name of a program, or the interpreter named on the
 * first line of a script, is somebody else's text, and a control byte in it
 * would act on the terminal or the window that shows the sentence it is in.
 * Each unit goes through wpe_shown_unit (a control byte becomes ^X, a tab a
 * blank); the copy ends before the unit that does not fit, never inside one.
 * Return: the bytes written, not counting the NUL.
 */
static inline size_t wpe_shown_copy(char *out, size_t n, const char *text)
{
 const unsigned char *s = (const unsigned char *)text;
 WpeShownUnit u;
 size_t at = 0, take;

 if (n == 0)
  return 0;
 while (*s)
 {
  u = wpe_shown_unit(s, (int)strlen((const char *)s));
  take = (size_t)u.bytes;
  if (u.kind == WPE_SHOWN_ESCAPE)
   take = (size_t)u.len;
  else if (u.kind == WPE_SHOWN_TAB)
   take = 1;
  if (at + take > n - 1)
   break;
  if (u.kind == WPE_SHOWN_ESCAPE)
   memcpy(out + at, u.text, take);
  else if (u.kind == WPE_SHOWN_TAB)
   out[at] = ' ';
  else
   memcpy(out + at, s, take);
  at += take;
  if (u.bytes < 1)
   u.bytes = 1;
  s += u.bytes;
 }
 out[at] = '\0';
 return at;
}

/**
 * wpe_print_shown_units - Write a text that is not ours to a terminal, with
 * no line end, so a line can hold it between words of our own.
 * @out: the stream; @text: what it says.
 *
 * What the user gets: a file name, a display name or the words of an error
 * can hold a control byte that would rename or recolour the terminal the
 * editor ends on.  Each unit goes through wpe_shown_unit, so the terminal
 * gets the same safe text a box shows (a control byte as ^X, a tab as a
 * blank).  The one writer of such a text to a terminal, for the editor and
 * for the sandbox helper alike.
 */
static inline void wpe_print_shown_units(FILE *out, const char *text)
{
 const unsigned char *s = (const unsigned char *)text;
 WpeShownUnit u;

 while (*s)
 {
  u = wpe_shown_unit(s, (int)strlen((const char *)s));
  if (u.kind == WPE_SHOWN_ESCAPE)
   fwrite(u.text, 1, (size_t)u.len, out);
  else if (u.kind == WPE_SHOWN_TAB)
   fputc(' ', out);
  else
   fwrite(s, 1, (size_t)u.bytes, out);
  if (u.bytes < 1)
   u.bytes = 1;
  s += u.bytes;
 }
}

#endif
