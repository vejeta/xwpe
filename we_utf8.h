/* we_utf8.h -- what a character of a row is: the one rule.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   The keys, the screen, the mouse and the owner of the text's positions all
   read a row of bytes by this rule, so a key step, a drawn cell, a clicked
   cell and a cursor column always cover the same bytes.  The functions are
   static inline, one source for every file that includes this header, so the
   owner of the text (we_buffer.c) and its C test can use the rule without
   linking the editor. */

#ifndef WE_UTF8_H
#define WE_UTF8_H

#include <ctype.h>
#include <string.h>
#include <wchar.h>

/* The C test that links the owner of the text alone is built before the
   feature macros that declare wcwidth are set; the declaration is the
   library's own, so repeating it is harmless where it is already there.  A
   library that gives it as a macro (FreeBSD) has declared it. */
#ifndef wcwidth
int wcwidth(wchar_t c);
#endif

/* True for a UTF-8 lead byte (start of a 2..4 byte sequence). */
#define UTF8_IS_LEAD(c) ((c) >= 0xC0 && (c) < 0xFE)

/* The most bytes one UTF-8 character takes. */
#define E_UTF8_MAX_BYTES 4

/* The smallest code point each sequence length may carry (a shorter form of
   it is an overlong encoding), the surrogates, and the last code point. */
#define E_UTF8_MIN_2_BYTES   0x80
#define E_UTF8_MIN_3_BYTES   0x800
#define E_UTF8_MIN_4_BYTES   0x10000
#define E_UTF8_SURROGATE_LO  0xD800
#define E_UTF8_SURROGATE_HI  0xDFFF
#define E_UTF8_LAST_CODEPOINT 0x10FFFF

/**
 * e_utf8_is_name_byte - Is @c of a name: a letter, a digit, an underscore, or
 * a byte of a letter beyond ASCII?
 *
 * What the user gets: the list of a file's symbols and the cursor that is kept
 * through a rename take the same bytes for a name, in any script.
 */
static inline int e_utf8_is_name_byte(unsigned char c)
{
 return isalnum(c) || c == '_' || c >= 0x80;
}

/**
 * e_utf8_charlen - Bytes a character takes by its first byte alone: 1 for
 * ASCII and for a byte that starts no character, 2 to 4 for a lead byte.
 */
static inline int e_utf8_charlen(unsigned char c)
{
 if (c < 0x80) return 1;
 if ((c & 0xE0) == 0xC0) return 2;
 if ((c & 0xF0) == 0xE0) return 3;
 if ((c & 0xF8) == 0xF0) return 4;
 return 1;
}

/**
 * e_utf8_seq_len - Bytes of the character that starts at @s, when only @avail
 * bytes of the string may be read.
 * @s: the first byte of the character; @avail: the bytes it may read, or
 * E_UTF8_UNBOUNDED for a string that ends in a NUL byte.
 *
 * A text that ends inside a character (a file, a field or a paste cut after
 * the first byte of an `€`) never makes a caller read or step past its end:
 * a lead byte that is not followed by all its continuation bytes is one byte
 * long, and is drawn as the replacement glyph.
 * Return: 1 to 4.
 */
static inline int e_utf8_seq_len(const unsigned char *s, int avail)
{
 int n = e_utf8_charlen(s[0]), i;

 if (n > avail)
  return(1);
 for (i = 1; i < n; i++)
  if ((s[i] & 0xC0) != 0x80)
   return(1);
 return(n);
}

/**
 * e_utf8_is_continuation - Is @c a continuation byte (10xxxxxx), never the
 * start of a character?
 */
static inline int e_utf8_is_continuation(unsigned char c)
{
 return((c & 0xC0) == 0x80);
}

/**
 * e_utf8_head_bytes - How many of the first @room bytes of @text to keep, so
 * that no character is cut.
 * @text: the bytes; @len: how many there are; @room: the most to keep.
 */
static inline size_t e_utf8_head_bytes(const char *text, size_t len, size_t room)
{
 if (len <= room)
  return(len);
 while (room > 0 && e_utf8_is_continuation((unsigned char)text[room]))
  room--;
 return(room);
}

/**
 * e_utf8_is_text - Are the @len bytes at @text whole characters with no NUL,
 * so that another program can be handed them as text?
 */
static inline int e_utf8_is_text(const char *text, size_t len)
{
 const unsigned char *s = (const unsigned char *)text;
 size_t i = 0;
 int n;

 while (i < len)
 {
  n = e_utf8_seq_len(s + i, len - i < 4 ? (int)(len - i) : 4);
  if (!s[i] || (n == 1 && s[i] >= 0x80))
   return(0);
  i += (size_t)n;
 }
 return(1);
}

/**
 * e_utf8_is_lead - Is @c the first byte of a sequence of two bytes or more?
 * @c: a byte of a row.
 *
 * A row walker asks it for a byte that is no character, to tell two things
 * the user sees apart: a lead byte whose sequence the row cuts short, or
 * whose bytes UTF-8 does not allow, promised a character and broke it, so
 * the reader is shown that something is missing; a byte that starts no
 * sequence (a continuation byte on its own) promised nothing and is shown as
 * itself, as the terminal has always shown it.  The shape of a sequence is
 * the owner's, so a walker never tests the byte itself.
 * Return: 1 for a lead byte, 0 for any other.
 */
static inline int e_utf8_is_lead(unsigned char c)
{
 return(UTF8_IS_LEAD(c));
}

/**
 * e_utf8_glyph_floor - The first byte of the glyph that covers column @x of
 * the row @s of @len bytes: @x itself when a glyph starts there or the row
 * ends there.
 *
 * A byte that is no continuation byte always starts a glyph.  A
 * continuation byte starts one unless a lead byte up to three bytes before
 * it has all its continuation bytes in the row and so covers it: the
 * answer e_utf8_char_before gives going left, so the cursor's steps and this
 * test agree byte for byte.  A column past the row's end is the end.  The
 * owner of the text's positions and the owner of a search both ask it where
 * a character starts, so a mark and a hit never disagree about one.
 * Return: the column of the glyph's first byte, 0 to @len.
 */
static inline int e_utf8_glyph_floor(const unsigned char *s, int len, int x)
{
 int k, lead;

 if (x >= len)
  return(len);
 if (x <= 0 || !e_utf8_is_continuation(s[x]))
  return(x < 0 ? 0 : x);
 for (k = 1; k < E_UTF8_MAX_BYTES && k <= x; k++)
 {
  lead = x - k;
  if (e_utf8_seq_len(s + lead, len - lead) > k)
   return(lead);
 }
 return(x);
}

/**
 * e_utf8_to_codepoint - The code point of the @len bytes at @buf, or -1 when
 * they are not a sequence of a lead byte and its continuation bytes.
 */
static inline int e_utf8_to_codepoint(unsigned char *buf, int len)
{
 if (len >= 2 && (buf[0] & 0xE0) == 0xC0)
  return ((buf[0] & 0x1F) << 6) | (buf[1] & 0x3F);
 if (len >= 3 && (buf[0] & 0xF0) == 0xE0)
  return ((buf[0] & 0x0F) << 12) | ((buf[1] & 0x3F) << 6) | (buf[2] & 0x3F);
 if (len >= 4 && (buf[0] & 0xF8) == 0xF0)
  return ((buf[0] & 0x07) << 18) | ((buf[1] & 0x3F) << 12) |
         ((buf[2] & 0x3F) << 6) | (buf[3] & 0x3F);
 return -1;
}

/**
 * e_utf8_encode - The UTF-8 bytes of the code point @cp.
 * @cp: 0 to E_UTF8_LAST_CODEPOINT, not a surrogate; @out: receives the bytes.
 *
 * The one place that knows the shape of a sequence going out, as
 * e_utf8_to_codepoint is the one that knows it coming in, so a code point the
 * editor makes up (the search owner's stand-in for a stray byte) is written
 * exactly as e_utf8_glyph_at reads it back.  A number past the last code
 * point (a screen cell's handle of a cluster is one) or a negative one is no
 * character: nothing is written, so it never becomes bytes by accident.
 * Return: the bytes written, 1 to E_UTF8_MAX_BYTES; 0 for no character.
 */
static inline int e_utf8_encode(int cp, unsigned char out[E_UTF8_MAX_BYTES])
{
 if (cp < 0 || cp > E_UTF8_LAST_CODEPOINT)
  return(0);
 if (cp < E_UTF8_MIN_2_BYTES)
 {
  out[0] = (unsigned char)cp;
  return(1);
 }
 if (cp < E_UTF8_MIN_3_BYTES)
 {
  out[0] = (unsigned char)(0xC0 | (cp >> 6));
  out[1] = (unsigned char)(0x80 | (cp & 0x3F));
  return(2);
 }
 if (cp < E_UTF8_MIN_4_BYTES)
 {
  out[0] = (unsigned char)(0xE0 | (cp >> 12));
  out[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
  out[2] = (unsigned char)(0x80 | (cp & 0x3F));
  return(3);
 }
 out[0] = (unsigned char)(0xF0 | (cp >> 18));
 out[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
 out[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
 out[3] = (unsigned char)(0x80 | (cp & 0x3F));
 return(4);
}

/**
 * e_utf8_scalar_is_valid - Is @cp, decoded from @n bytes, a character UTF-8
 * allows in that many bytes?
 *
 * Bytes of the right shape can still be no character: an overlong form
 * (C0 80), a surrogate (ED A0 80) or a lead above F4.  They are not shown
 * as a character.
 */
static inline int e_utf8_scalar_is_valid(int cp, int n)
{
 if (n == 2)
  return(cp >= E_UTF8_MIN_2_BYTES);
 if (n == 3)
  return(cp >= E_UTF8_MIN_3_BYTES &&
         (cp < E_UTF8_SURROGATE_LO || cp > E_UTF8_SURROGATE_HI));
 return(cp >= E_UTF8_MIN_4_BYTES && cp <= E_UTF8_LAST_CODEPOINT);
}

/**
 * e_utf8_glyph_at - The glyph that starts at @s: its bytes, what to draw for
 * it and how many columns it takes.
 * @s: the first byte; @avail: the bytes that may be read.
 * @codepoint: receives the character, or 0 when the bytes are no character
 * the terminal can show (a stray byte, a cut sequence, or bytes of a good
 * shape that are invalid as UTF-8: an overlong form, a surrogate, a lead
 * above F4); the caller then draws its replacement.
 * @cols: receives the columns the glyph takes, at least 1.
 *
 * The one place that decides what a glyph is, for the keys, the screen, the
 * cursor and the mouse alike: the bytes are one glyph exactly when
 * e_utf8_seq_len says so, so a key step, a drawn cell and a clicked cell
 * always cover the same bytes, whatever the file holds.
 * Return: the bytes of the glyph, 1 to 4.
 */
static inline int e_utf8_glyph_at(const unsigned char *s, int avail,
                                  int *codepoint, int *cols)
{
 int n = e_utf8_seq_len(s, avail);
 int cp, w;

 *codepoint = 0;
 *cols = 1;
 if (n < 2)
  return(n);
 cp = e_utf8_to_codepoint((unsigned char *)s, n);
 if (!e_utf8_scalar_is_valid(cp, n))
  return(n);
 *codepoint = cp;
 w = wcwidth((wchar_t)cp);
 if (w > 1)
  *cols = w;
 return(n);
}

/**
 * e_utf8_visual_step - Walk one glyph of a row while counting screen columns.
 * @s: the row; @i: the byte the glyph starts at; @len: the row's bytes.
 * @j: the columns the row has taken beyond one per byte so far.
 *
 * A multi-byte glyph is one cursor step per byte but only its display width
 * wide, and a byte that is no character is one column: this adds the
 * glyph's (columns - bytes) to *@j.
 * Return: the number of continuation bytes the caller's loop skips, 0 for a
 * glyph of one byte.
 */
static inline int e_utf8_visual_step(unsigned char *s, int i, int len, int *j)
{
 int codepoint, cols;
 int nb = e_utf8_glyph_at(s + i, len - i, &codepoint, &cols);

 *j += cols - nb;
 return nb - 1;
}

/**
 * e_utf8_char_before - Where the character that ends just before @pos
 * starts, read by the same rule as e_utf8_seq_len.
 * @s: the text; @pos: a character boundary, 1 or more; @len: the bytes of
 * @s that may be read.
 *
 * Left and Backspace step over exactly what Right and Delete step over
 * and what the screen draws as one glyph: a whole character, or one byte
 * of a cut one (a lead byte without all its continuation bytes, a stray
 * continuation byte, a Latin-1 letter).  Every byte that is not a
 * continuation starts a character, so the walk looks back at most to the
 * lead byte the character could have.
 * Return: the first byte of that character, from 0 to @pos - 1.
 */
static inline int e_utf8_char_before(const unsigned char *s, int pos, int len)
{
 int lead = pos - 1;

 while (lead > 0 && pos - lead < E_UTF8_MAX_BYTES && e_utf8_is_continuation(s[lead]))
  lead--;
 if (e_utf8_is_continuation(s[lead]))
  return(pos - 1);
 if (lead + e_utf8_seq_len(s + lead, len - lead) < pos)
  return(pos - 1);
 return(lead);
}

/* The cluster rule below asks the shown-form owner which width-0 characters
   are no marks (we_shown.h includes this header, after its predicates). */
#include "we_shown.h"

/* The most marks of one cluster that are kept to be drawn; the rest belong to
   the cluster's bytes but are not drawn. */
#define E_CLUSTER_MAX_MARKS 4

/* The most bytes one cluster holds: its base and the marks kept to be drawn,
   each at most E_UTF8_MAX_BYTES. */
#define E_CLUSTER_MAX_BYTES (E_UTF8_MAX_BYTES * (1 + E_CLUSTER_MAX_MARKS))

/* What e_utf8_scalar_at answers for bytes that are no character. */
#define E_UTF8_NO_CHARACTER (-1)

/* The most columns a cluster takes: a wide base. */
#define E_CLUSTER_WIDE_COLS 2

/* One character of a row as the user sees it: a base and the marks after it. */
typedef struct {
 int bytes;                       /* every byte of the cluster, all marks */
 int base_bytes;                  /* the bytes of the cluster's first code point */
 int drawn_bytes;                 /* the bytes of the base and the marks kept to draw */
 int cols;                        /* 1 or 2, never 0 */
 int base;                        /* what to draw; ' ' for marks alone; 0 = no character */
 int nmarks;                      /* marks kept to draw, 0..E_CLUSTER_MAX_MARKS */
 int marks[E_CLUSTER_MAX_MARKS];
} EUtf8Cluster;

/**
 * e_utf8_scalar_cols - The columns the locale's wcwidth gives a code point:
 * the one place the editor asks for a width.
 * @cp: the code point.
 *
 * ncurses moves the terminal's cursor by this width, so a private table
 * would disagree with the library that draws.  A value that is no character
 * (past U+10FFFF, a surrogate, negative) has no columns, so a handle or a
 * stray number never reaches wcwidth.
 * Return: 0 to 2 for a character the locale knows, -1 for one it does not or
 * for no character.
 */
static inline int e_utf8_scalar_cols(int cp)
{
 if (cp < 0 || cp > E_UTF8_LAST_CODEPOINT)
  return(-1);
 if (cp >= E_UTF8_SURROGATE_LO && cp <= E_UTF8_SURROGATE_HI)
  return(-1);
 return(wcwidth((wchar_t)cp));
}

/**
 * e_utf8_scalar_at - The code point that starts at @s and the bytes it takes.
 * @s: the first byte; @avail: the bytes that may be read; @cp: receives the
 * character, or E_UTF8_NO_CHARACTER for a stray byte, a cut sequence or bytes
 * of a good shape that UTF-8 does not allow.
 *
 * The same bytes e_utf8_seq_len and e_utf8_glyph_at read as one glyph, with
 * no column answer: for the pattern engine, the wire units and the cluster
 * rule, which asks the width of a cluster and not of a code point.
 * Return: the bytes of the character, 1 to 4.
 */
static inline int e_utf8_scalar_at(const unsigned char *s, int avail, int *cp)
{
 int n = e_utf8_seq_len(s, avail);
 int v;

 *cp = E_UTF8_NO_CHARACTER;
 if (n == 1)
 {
  if (s[0] < E_UTF8_MIN_2_BYTES)
   *cp = s[0];
  return(1);
 }
 v = e_utf8_to_codepoint((unsigned char *)s, n);
 if (e_utf8_scalar_is_valid(v, n))
  *cp = v;
 return(n);
}

/**
 * e_utf8_codepoints - How many code points the @n bytes at @s hold: the keys
 * the terminal reader makes of them, one for each.
 */
static inline int e_utf8_codepoints(const unsigned char *s, int n)
{
 int i, count = 0;

 for (i = 0; i < n; i++)
  if (!e_utf8_is_continuation(s[i]))
   count++;
 return count;
}

/**
 * e_utf8_string_is_valid - Is the whole string well-formed UTF-8?
 * @s: a NUL-terminated string.
 *
 * Every character is read as e_utf8_scalar_at reads it, so a stray byte, a
 * cut sequence, an overlong form, a surrogate and a character past U+10FFFF
 * all make it invalid.  For a name that must reach a program that takes only
 * UTF-8 (a path, a folder).
 * Return: 1 when it is, 0 when it is not.
 */
static inline int e_utf8_string_is_valid(const char *s)
{
 const unsigned char *u = (const unsigned char *)s;
 int left = (int)strlen(s), cp, n;

 while (left > 0)
 {
  n = e_utf8_scalar_at(u, left, &cp);
  if (cp == E_UTF8_NO_CHARACTER)
   return(0);
  u += n;
  left -= n;
 }
 return(1);
}

/**
 * e_utf8_is_control - Is @cp a control: a C0 control, DEL or a C1 control?
 * A tab is one.  A control is drawn as itself or an escape and takes no
 * marks.
 */
static inline int e_utf8_is_control(int cp)
{
 if (cp < WPE_SHOWN_BLANK)
  return(1);
 return(cp >= WPE_SHOWN_DEL && cp <= WPE_SHOWN_C1_LAST);
}

/**
 * e_utf8_is_mark - Is @cp a mark: a character the locale gives no column that
 * belongs to the letter before it?
 * @cp: the code point, or E_UTF8_NO_CHARACTER.
 *
 * A valid code point of width 0 that is not a control, not a character that
 * reorders text (wpe_shown_is_format_char) and not an invisible one that
 * joins nothing (wpe_shown_is_invisible_char).  In a locale that knows no
 * width 0 (the C locale gives -1 for every accent) nothing is a mark, so
 * every code point keeps a cell of its own, as it is drawn there.
 */
static inline int e_utf8_is_mark(int cp)
{
 if (cp < 0 || e_utf8_is_control(cp))
  return(0);
 if (wpe_shown_is_format_char((unsigned long)cp) ||
     wpe_shown_is_invisible_char((unsigned long)cp))
  return(0);
 return(e_utf8_scalar_cols(cp) == 0);
}

/**
 * e_utf8_takes_marks - Can marks join @cp, so that it is the base of a
 * cluster?
 * @cp: the code point, or E_UTF8_NO_CHARACTER.
 *
 * Not a stray byte, a control, a character that reorders text or an invisible
 * one: a mark after those is a cluster of its own, one cell on a blank.
 */
static inline int e_utf8_takes_marks(int cp)
{
 if (cp < 0 || e_utf8_is_control(cp))
  return(0);
 if (wpe_shown_is_format_char((unsigned long)cp) ||
     wpe_shown_is_invisible_char((unsigned long)cp))
  return(0);
 return(!e_utf8_is_mark(cp));
}

/**
 * e_utf8_cluster_at - The character of a row that starts at @s: a base and
 * every mark after it, how many columns it takes and what to draw.
 * @s: the first byte; @avail: the bytes that may be read, 1 or more;
 * @c: receives the cluster.
 *
 * The one place that decides what one character of a row is, so a key step,
 * a drawn cell, a clicked cell and a cursor column cover the same bytes.  It
 * takes 1 or 2 columns, never 0: a place always has a cell, so no loop loses
 * progress and the cursor always has somewhere to stand.  Marks with no base
 * before them (the row's start, after a tab, a control, a stray byte or an
 * invisible character) are a cluster of their own drawn on a blank.  Marks
 * past E_CLUSTER_MAX_MARKS stay in the bytes and are kept in the file but not
 * drawn.  A stray byte or a cut sequence is one byte of base 0, as the glyph
 * reader makes it.
 * Return: the bytes of the cluster, all marks included; 0 when @avail is
 * less than 1.
 */
static inline int e_utf8_cluster_at(const unsigned char *s, int avail,
                                    EUtf8Cluster *c)
{
 int cp, w, n, at, mark, mn;

 c->bytes = 0;
 c->base_bytes = 0;
 c->drawn_bytes = 0;
 c->cols = 1;
 c->base = 0;
 c->nmarks = 0;
 for (mn = 0; mn < E_CLUSTER_MAX_MARKS; mn++)
  c->marks[mn] = 0;
 if (avail < 1)
  return(0);
 n = e_utf8_scalar_at(s, avail, &cp);
 c->bytes = n;
 c->base_bytes = n;
 c->drawn_bytes = n;
 if (cp != E_UTF8_NO_CHARACTER)
  c->base = cp;
 at = n;
 if (e_utf8_is_mark(cp))
 {
  c->base = WPE_SHOWN_BLANK;
  c->drawn_bytes = 0;
  at = 0;
 }
 else if (!e_utf8_takes_marks(cp))
  return(n);
 else
 {
  w = e_utf8_scalar_cols(cp);
  if (w >= E_CLUSTER_WIDE_COLS)
   c->cols = E_CLUSTER_WIDE_COLS;
 }
 while (at < avail)
 {
  mn = e_utf8_scalar_at(s + at, avail - at, &mark);
  if (!e_utf8_is_mark(mark))
   break;
  if (c->nmarks < E_CLUSTER_MAX_MARKS)
  {
   c->marks[c->nmarks++] = mark;
   c->drawn_bytes = at + mn;
  }
  at += mn;
 }
 c->bytes = at;
 return(at);
}

/**
 * e_utf8_cluster_of_scalars - The cluster of the code points a cell holds.
 * @cps: the cell's code points, @count of them, 0 for none; @c: receives it.
 *
 * A terminal of its own (we_vterm.c) hands over what the program sent as the
 * code points of one cell, its letter first and then the marks that belong to
 * it, and the same rule that reads a row of the editor's text decides which
 * of them are one character here: a cell is drawn whole, and a cell no
 * program filled is a blank.  Marks past E_CLUSTER_MAX_MARKS are dropped, as
 * they are in a row.  The cluster has no text of its own: @c->bytes,
 * @c->base_bytes and @c->drawn_bytes stay 0.
 * Return: the code points the cluster took, from 0 to @count.
 */
static inline int e_utf8_cluster_of_scalars(const int *cps, int count,
                                            EUtf8Cluster *c)
{
 int at = 0, mn, mark;

 c->bytes = 0;
 c->base_bytes = 0;
 c->drawn_bytes = 0;
 c->cols = 1;
 c->base = WPE_SHOWN_BLANK;
 c->nmarks = 0;
 for (mn = 0; mn < E_CLUSTER_MAX_MARKS; mn++)
  c->marks[mn] = 0;
 if (cps == NULL || count < 1 || cps[0] < 1)
  return(0);
 if (e_utf8_takes_marks(cps[0]))
 {
  c->base = cps[0];
  if (e_utf8_scalar_cols(cps[0]) >= E_CLUSTER_WIDE_COLS)
   c->cols = E_CLUSTER_WIDE_COLS;
  at = 1;
 }
 for (mn = at; mn < count; mn++)
 {
  mark = cps[mn];
  if (!e_utf8_is_mark(mark))
   break;
  if (c->nmarks < E_CLUSTER_MAX_MARKS)
   c->marks[c->nmarks++] = mark;
  at = mn + 1;
 }
 return(at);
}

/**
 * e_utf8_cluster_floor - The first byte of the cluster that covers byte @x of
 * the row @s of @len bytes: @x itself when a cluster starts there or the row
 * ends there.
 *
 * The cursor, a block mark and a hit stand only on places this returns, so
 * none of them sits between a letter and its accent.  It reads the same
 * clusters a walk from the row's start by e_utf8_cluster_at visits: it backs
 * up over the marks before @x to the base they belong to, or to the first of
 * them when no base takes them.  The walk is as long as the run of marks, at
 * most the row.
 * Return: the column of the cluster's first byte, 0 to @len.
 */
static inline int e_utf8_cluster_floor(const unsigned char *s, int len, int x)
{
 int p, q, prev, cp;

 p = e_utf8_glyph_floor(s, len, x);
 if (p >= len || p <= 0)
  return(p);
 e_utf8_scalar_at(s + p, len - p, &cp);
 if (!e_utf8_is_mark(cp))
  return(p);
 q = p;
 while (q > 0)
 {
  prev = e_utf8_char_before(s, q, len);
  e_utf8_scalar_at(s + prev, len - prev, &cp);
  if (!e_utf8_is_mark(cp))
  {
   if (e_utf8_takes_marks(cp))
    return(prev);
   return(q);
  }
  q = prev;
 }
 return(q);
}

/**
 * e_utf8_cluster_before - Where the cluster that ends just before @pos
 * starts.
 * @s: the text; @pos: a cluster boundary, 1 or more; @len: the bytes of @s
 * that may be read.
 *
 * Left steps over exactly what Right and Delete take.
 * Return: the first byte of that cluster, from 0 to @pos - 1.
 */
static inline int e_utf8_cluster_before(const unsigned char *s, int pos, int len)
{
 return(e_utf8_cluster_floor(s, len, pos - 1));
}

/**
 * e_utf8_cluster_after - Where the cluster that starts at @pos ends.
 * @s: the text; @pos: a cluster boundary; @len: the bytes of @s that may be
 * read.
 *
 * The next place of a row: Right and Delete step over exactly this, and
 * e_utf8_cluster_before is the previous place, so the two agree byte for
 * byte.  A letter and the accents typed after it are one place.
 * Return: the first byte after the cluster, @pos itself at the row's end.
 */
static inline int e_utf8_cluster_after(const unsigned char *s, int pos, int len)
{
 EUtf8Cluster c;

 if (pos >= len)
  return(len < pos ? pos : len);
 return(pos + e_utf8_cluster_at(s + pos, len - pos, &c));
}

/* ---- places: a sequence of emoji is one place ----
 *
 * A cluster (above) is what the screen draws in a cell or two: a letter and
 * its marks.  A place is what a key, a click, Find and the wrap take whole,
 * and it may be several clusters: an emoji joined to the next one by a
 * zero-width joiner (UAX #29, GB11), a pair of regional letters (a flag,
 * GB12 and GB13), an emoji with its skin tone or tag characters (a flag of
 * a region).  The cells stay what each cluster takes, the sum the
 * terminal's wcwidth gives, so the cursor stands where xterm, VTE, kitty and
 * tmux draw; only the steps change.  The walks are bounded: a place holds at
 * most E_PLACE_MAX_UNITS clusters and the run of regional letters behind a
 * place is counted over at most E_PLACE_RI_BOUND of them, as the marks of a
 * cluster are bounded, so no key walks a long run again. */
#define E_PLACE_MAX_UNITS 32
#define E_PLACE_RI_BOUND 64
#define E_PLACE_ZWJ 0x200D
#define E_PLACE_REGIONAL_FIRST 0x1F1E6
#define E_PLACE_REGIONAL_LAST 0x1F1FF
#define E_PLACE_TONE_FIRST 0x1F3FB
#define E_PLACE_TONE_LAST 0x1F3FF
#define E_PLACE_TAG_FIRST 0xE0020
#define E_PLACE_TAG_LAST 0xE007F

/** e_utf8_is_pictographic - Extended_Pictographic (Unicode 15), the emoji a
    joiner may join, as UAX #29 lists them. */
static inline int e_utf8_is_pictographic(int cp)
{
 static const int ranges[][2] = {
  {0xA9, 0xA9}, {0xAE, 0xAE}, {0x203C, 0x203C}, {0x2049, 0x2049},
  {0x2122, 0x2122}, {0x2139, 0x2139}, {0x2194, 0x2199}, {0x21A9, 0x21AA},
  {0x231A, 0x231B}, {0x2328, 0x2328}, {0x2388, 0x2388}, {0x23CF, 0x23CF},
  {0x23E9, 0x23F3}, {0x23F8, 0x23FA}, {0x24C2, 0x24C2}, {0x25AA, 0x25AB},
  {0x25B6, 0x25B6}, {0x25C0, 0x25C0}, {0x25FB, 0x25FE}, {0x2600, 0x2605},
  {0x2607, 0x2612}, {0x2614, 0x2685}, {0x2690, 0x2705}, {0x2708, 0x2712},
  {0x2714, 0x2714}, {0x2716, 0x2716}, {0x271D, 0x271D}, {0x2721, 0x2721},
  {0x2728, 0x2728}, {0x2733, 0x2734}, {0x2744, 0x2744}, {0x2747, 0x2747},
  {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757},
  {0x2763, 0x2767}, {0x2795, 0x2797}, {0x27A1, 0x27A1}, {0x27B0, 0x27B0},
  {0x27BF, 0x27BF}, {0x2934, 0x2935}, {0x2B05, 0x2B07}, {0x2B1B, 0x2B1C},
  {0x2B50, 0x2B50}, {0x2B55, 0x2B55}, {0x3030, 0x3030}, {0x303D, 0x303D},
  {0x3297, 0x3297}, {0x3299, 0x3299}, {0x1F000, 0x1F0FF},
  {0x1F10D, 0x1F10F}, {0x1F12F, 0x1F12F}, {0x1F16C, 0x1F171},
  {0x1F17E, 0x1F17F}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A},
  {0x1F1AD, 0x1F1E5}, {0x1F201, 0x1F20F}, {0x1F21A, 0x1F21A},
  {0x1F22F, 0x1F22F}, {0x1F232, 0x1F23A}, {0x1F23C, 0x1F23F},
  {0x1F249, 0x1F3FA}, {0x1F400, 0x1F53D}, {0x1F546, 0x1F64F},
  {0x1F680, 0x1F6FF}, {0x1F774, 0x1F77F}, {0x1F7D5, 0x1F7FF},
  {0x1F80C, 0x1F80F}, {0x1F848, 0x1F84F}, {0x1F85A, 0x1F85F},
  {0x1F888, 0x1F88F}, {0x1F8AE, 0x1F8FF}, {0x1F90C, 0x1F93A},
  {0x1F93C, 0x1F945}, {0x1F947, 0x1FAFF}, {0x1FC00, 0x1FFFD}
 };
 unsigned i;

 for (i = 0; i < sizeof ranges / sizeof ranges[0]; i++)
  if (cp >= ranges[i][0] && cp <= ranges[i][1])
   return(1);
 return(0);
}

/** e_utf8_is_regional - A regional indicator letter: two make a flag. */
static inline int e_utf8_is_regional(int cp)
{
 return(cp >= E_PLACE_REGIONAL_FIRST && cp <= E_PLACE_REGIONAL_LAST);
}

/** e_utf8_is_tone - A skin tone, which has cells of its own. */
static inline int e_utf8_is_tone(int cp)
{
 return(cp >= E_PLACE_TONE_FIRST && cp <= E_PLACE_TONE_LAST);
}

/** e_utf8_is_extend_emoji - A skin tone or a tag character: what an emoji
    takes after it (UAX #29 Extend). */
static inline int e_utf8_is_extend_emoji(int cp)
{
 return(e_utf8_is_tone(cp) || (cp >= E_PLACE_TAG_FIRST && cp <= E_PLACE_TAG_LAST));
}

/** e_utf8_unit_base - The code point a cluster that starts at @p is based on. */
static inline int e_utf8_unit_base(const unsigned char *s, int len, int p)
{
 EUtf8Cluster c;

 if (p >= len)
  return(0);
 e_utf8_cluster_at(s + p, len - p, &c);
 return(c.base);
}

/** e_utf8_regionals_before - How many clusters based on a regional letter
    stand right before @pos (a letter may carry an accent), counted over at
    most E_PLACE_RI_BOUND. */
static inline int e_utf8_regionals_before(const unsigned char *s, int len, int pos)
{
 int n = 0, p = pos, q;

 while (p > 0 && n < E_PLACE_RI_BOUND)
 {
  q = e_utf8_cluster_floor(s, len, p - 1);
  if (!e_utf8_is_regional(e_utf8_unit_base(s, len, q)))
   break;
  n++;
  p = q;
 }
 return(n);
}

/** e_utf8_ends_in_joiner - Do the bytes before @end end in a zero-width joiner? */
static inline int e_utf8_ends_in_joiner(const unsigned char *s, int start, int end)
{
 return(end - start >= 3 && s[end - 3] == 0xE2 && s[end - 2] == 0x80 &&
        s[end - 1] == 0x8D);
}

/** e_utf8_ends_in_half_sequence - Does the text @s of @n bytes end in what an
    emoji sequence goes on from: a joiner, or a letter of a flag? */
static inline int e_utf8_ends_in_half_sequence(const unsigned char *s, int n)
{
 if (n <= 0)
  return(0);
 return(e_utf8_ends_in_joiner(s, 0, n) ||
        e_utf8_is_regional(e_utf8_unit_base(s, n, e_utf8_cluster_before(s, n, n))));
}

/** e_utf8_sequence_goes_on - Does the character @cp go on with the emoji
    sequence the first @n bytes of @s end in the middle of: an emoji behind a
    joiner, a letter of a flag behind another? */
static inline int e_utf8_sequence_goes_on(const unsigned char *s, int n, int cp)
{
 if (e_utf8_is_regional(cp))
  return(!e_utf8_ends_in_joiner(s, 0, n) && e_utf8_ends_in_half_sequence(s, n));
 return(e_utf8_is_pictographic(cp) && e_utf8_ends_in_joiner(s, 0, n));
}

/**
 * e_utf8_place_end - Where the place that starts at @pos ends.
 * @s: the text; @pos: a place boundary; @len: the bytes that may be read.
 *
 * The next place of a row, for Right, Delete, a click, Find and the wrap.
 * Return: the first byte after the place, @pos itself at the row's end.
 */
static inline int e_utf8_place_end(const unsigned char *s, int pos, int len)
{
 EUtf8Cluster c;
 int end, base, units = 1, cp, k, flag_open = 0, pictographic;

 if (pos >= len)
  return(len < pos ? pos : len);
 end = pos + e_utf8_cluster_at(s + pos, len - pos, &c);
 base = c.base;
 pictographic = e_utf8_is_pictographic(base);
 if (!pictographic && !e_utf8_is_regional(base))
  return(end);
 if (e_utf8_is_regional(base))
 {
  int before = e_utf8_regionals_before(s, len, pos);

  /* Pairs run from the run's start; a run longer than the bound is paired
     over its first E_PLACE_RI_BOUND letters and its rest is single letters,
     so a walk back never has to count over the whole run. */
  flag_open = before < E_PLACE_RI_BOUND && before % 2 == 0;
 }
 while (end < len && units < E_PLACE_MAX_UNITS)
 {
  k = e_utf8_scalar_at(s + end, len - end, &cp);
  if (k < 1)
   break;
  if (flag_open && e_utf8_is_regional(cp))
   flag_open = 0;                               /* the second letter of the flag */
  else if (pictographic && ((cp >= E_PLACE_TONE_FIRST && cp <= E_PLACE_TONE_LAST) ||
                            (cp >= E_PLACE_TAG_FIRST && cp <= E_PLACE_TAG_LAST)))
   ;                                            /* a skin tone, a tag character */
  else if (pictographic && e_utf8_ends_in_joiner(s, pos, end) &&
           e_utf8_is_pictographic(cp))
   ;                                            /* the emoji a joiner joins */
  else
   break;
  end += e_utf8_cluster_at(s + end, len - end, &c);
  units++;
  if (!pictographic)
   break;                                       /* a flag is two letters, no more */
 }
 return(end);
}

/**
 * e_utf8_place_floor - The first byte of the place that covers byte @x of the
 * row @s of @len bytes: @x itself when a place starts there or the row ends
 * there.
 *
 * The cursor, a block mark and a hit stand only on places this returns, so
 * none of them sits inside an emoji sequence or between a letter and its
 * accent.
 * A search asks this twice for each hit of a line, so a byte below 0x80 is
 * answered at once: it is no mark and no emoji, and starts a place.
 * Return: the column of the place's first byte, 0 to @len.
 */
static inline int e_utf8_place_floor(const unsigned char *s, int len, int x)
{
 int u, cand, pq, cb, pb, p, n, before;

 if (x > 0 && x < len && s[x] < E_UTF8_MIN_2_BYTES)
  return(x);
 u = cand = e_utf8_cluster_floor(s, len, x);
 if (u <= 0 || u >= len)
  return(u);
 cb = e_utf8_unit_base(s, len, u);
 if (e_utf8_is_regional(cb))
 {
  /* the second letter of a flag, when the run's letters before it are odd */
  before = e_utf8_regionals_before(s, len, u);
  if (before < E_PLACE_RI_BOUND && before % 2 == 1)
   return(e_utf8_cluster_floor(s, len, u - 1));
  return(u);
 }
 if (!e_utf8_is_pictographic(cb) && !e_utf8_is_extend_emoji(cb))
  return(u);                    /* only an emoji, a tone or a tag joins what is before it */

 /* The start of the chain of clusters that join: a tone or a tag behind an
    emoji or behind another of them, an emoji behind a joiner.  The chain is
    walked back without a bound, a step for each cluster, and then forward
    from its start by e_utf8_place_end, which takes at most E_PLACE_MAX_UNITS
    clusters a time: Left and Right cut a long chain in the same places. */
 while (cand > 0)
 {
  pq = e_utf8_cluster_floor(s, len, cand - 1);
  cb = e_utf8_unit_base(s, len, cand);
  pb = e_utf8_unit_base(s, len, pq);
  if (!(e_utf8_is_pictographic(pb) || e_utf8_is_extend_emoji(pb)))
   break;
  if (!(e_utf8_is_extend_emoji(cb) ||
        (e_utf8_ends_in_joiner(s, pq, cand) && e_utf8_is_pictographic(cb))))
   break;
  cand = pq;
 }
 p = cand;
 while (p < len)
 {
  n = e_utf8_place_end(s, p, len);
  if (n > u)
   return(p);
  p = n;
 }
 return(u);
}

/**
 * e_utf8_place_before - Where the place that ends just before @pos starts:
 * Left and Backspace step over exactly what Right and Delete take.
 */
static inline int e_utf8_place_before(const unsigned char *s, int pos, int len)
{
 return(e_utf8_place_floor(s, len, pos - 1));
}

/**
 * e_utf8_last_scalar - Where the last code point before @pos starts: the one
 * step that is by code point, kept for a reader that must undo a single
 * typed code point (the command palette's input).
 * @s: the text; @pos: a boundary, 1 or more; @len: the bytes that may be
 * read.
 * Return: the first byte of that code point, from 0 to @pos - 1.
 */
static inline int e_utf8_last_scalar(const unsigned char *s, int pos, int len)
{
 return(e_utf8_char_before(s, pos, len));
}

/* The lead byte of the letters U+00C0 to U+00FF: two bytes, one cell each. */
#define E_UTF8_ACCENTED_LEAD 0xC3

/**
 * e_utf8_plain_letter - The bytes of the letter at @s when one look tells that
 * it is a character by itself of one cell: printable ASCII or an accented
 * Latin letter, with no mark behind it (a mark has another lead byte).
 * @avail: the bytes that may be read, 1 or more.
 * Return: 1 or 2, the bytes e_utf8_cluster_at gives; 0 when that must be asked.
 *
 * What the user gets: a large file with accents opens as fast as a plain one.
 */
static inline int e_utf8_plain_letter(const unsigned char *s, int avail)
{
 int n = 1;

 if (s[0] == E_UTF8_ACCENTED_LEAD && avail > 1 && (s[1] & 0xC0) == 0x80)
  n = 2;
 else if (s[0] < 0x20 || s[0] >= 0x7f)
  return(0);
 if (n < avail && s[n] >= 0x7f && s[n] != E_UTF8_ACCENTED_LEAD)
  return(0);
 return(n);
}

/* The shown-form owner's unit of a text asks the cluster rule above, so it is
   defined once this header is complete: we_shown.h is included again here,
   and a file that included we_shown.h first gets its unit from this include. */
#define WE_UTF8_CLUSTER_READY 1
#include "we_shown.h"

#endif
