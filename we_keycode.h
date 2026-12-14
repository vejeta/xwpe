/* we_keycode.h							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  The key space: which numbers are text and which are keys.
 *
 *  A key reader returns one int.  Before this header the int meant two
 *  things: the number of a character the user typed (U+044F is 1103) or the
 *  number of one of the editor's keys (Ctrl-Shift-letter is 1100..1125,
 *  Alt-Shift-letter 1024..1049, F1 is 314), and every reader had to remember
 *  to ask a flag which.  A typed "ya" came out as another key whenever a
 *  reader forgot.  The two now never share a number:
 *
 *    0                    no key
 *    below 0              a pointer event (a click), as it always was
 *    1..31 and 127        a control key: Ctrl-letter, Tab, Enter, Esc,
 *                         Backspace.  A keyboard sends these only for those
 *                         keys, and every dispatcher reads them as bytes
 *    32..0x10FFFF         text: the character with that Unicode number
 *                         (not 127, not a surrogate)
 *    0x200000 and above   a key: WPE_KEY(n), n being the number the key has
 *                         always had in keys.h and in the printed key tables
 *
 *  The band 0x110000..0x1FFFFF is empty on purpose, so a decoder that lets
 *  a 4-byte UTF-8 sequence through unchecked (up to 0x1FFFFF) still cannot
 *  produce a key.
 *
 *  Header only, so the unit tests and the tools that print the key tables
 *  link nothing new.
 */

#ifndef WE_KEYCODE_H
#define WE_KEYCODE_H

/** The first number of the key space, and the key with number @n in it. */
#define WPE_KEY_BASE         0x200000
#define WPE_KEY(n)           (WPE_KEY_BASE + (n))
/** The largest number a key can have inside the key space. */
#define WPE_KEY_NUMBER_MAX   0xFFFF
/** keys.h's convention for a shifted key: the plain code plus this (F1 is
    314, Shift-F1 is 826).  The termcap reader, which the terminal build does
    not use, reads Ctrl with a cursor key as the plain code plus the second. */
#define WPE_KEY_SHIFT_OFFSET 512
#define WPE_KEY_CTRL_OFFSET  514
/** The first and the last number of text, and the one control that is no text. */
#define WPE_TEXT_FIRST       32
#define WPE_TEXT_LAST        0x10FFFF
#define WPE_TEXT_DEL         127
/** What a malformed or impossible character becomes. */
#define WPE_TEXT_REPLACEMENT 0xFFFD
/** The UTF-16 surrogates, which are no characters. */
#define WPE_SURROGATE_FIRST  0xD800
#define WPE_SURROGATE_LAST   0xDFFF

/**
 * wpe_code_is_text - Is this code a character the user typed?
 * @c: what a key reader returned.
 *
 * What the user gains: a letter he types is inserted as that letter,
 * whatever its number.
 * Return: non-zero for 32..0x10FFFF, except 127 and the surrogates.
 */
static inline int wpe_code_is_text(int c)
{
 if (c < WPE_TEXT_FIRST || c > WPE_TEXT_LAST || c == WPE_TEXT_DEL)
  return(0);
 return(c < WPE_SURROGATE_FIRST || c > WPE_SURROGATE_LAST);
}

/**
 * wpe_code_is_key - Is this code one of the editor's own keys?
 * @c: what a key reader returned.
 *
 * What the user gains: a key never has the number of a letter, so no typed
 * character can run a command.
 * Return: non-zero for WPE_KEY(0) up to WPE_KEY(WPE_KEY_NUMBER_MAX).
 */
static inline int wpe_code_is_key(int c)
{
 return(c >= WPE_KEY(0) && c <= WPE_KEY(WPE_KEY_NUMBER_MAX));
}

/**
 * wpe_code_is_control - Is this code a control key (Ctrl-letter, Tab, Enter,
 * Esc, Backspace)?
 * @c: what a key reader returned.
 * Return: non-zero for 1..31 and 127.
 */
static inline int wpe_code_is_control(int c)
{
 return((c >= 1 && c < WPE_TEXT_FIRST) || c == WPE_TEXT_DEL);
}

/**
 * wpe_code_is_pointer - Is this code a pointer event, not a key?
 * @c: what a key reader returned.
 * Return: non-zero below zero.
 */
static inline int wpe_code_is_pointer(int c)
{
 return(c < 0);
}

/**
 * wpe_text_code - The code a reader returns for a character it decoded.
 * @cp: the decoded code point, as wide as the decoder can make it.
 *
 * What the user gains: a character is inserted as that character, and a
 * malformed sequence (a surrogate, a number past Unicode, a control byte
 * smuggled in as a long form) can never become a key or a command.
 * Return: @cp when it is text, WPE_TEXT_REPLACEMENT otherwise.
 */
static inline int wpe_text_code(long cp)
{
 if (cp < WPE_TEXT_FIRST || cp > WPE_TEXT_LAST)
  return(WPE_TEXT_REPLACEMENT);
 if (!wpe_code_is_text((int)cp))
  return(WPE_TEXT_REPLACEMENT);
 return((int)cp);
}

/** The most bytes one character takes in UTF-8. */
#define WPE_UTF8_MAX 4

/**
 * wpe_codepoint_utf8 - Write a character as UTF-8, the one boundary where
 * the key space meets bytes.
 * @cp: the character.
 * @out: room for WPE_UTF8_MAX bytes.
 *
 * What the user gains: a code that is no character (a key of the editor, a
 * number past Unicode, a surrogate) can never reach his file, a program's
 * terminal or the screen as invalid UTF-8; it is written as U+FFFD.  A
 * control byte below 128 is written as itself.
 * Return: how many bytes were written, 1 to WPE_UTF8_MAX.
 */
static inline int wpe_codepoint_utf8(int cp, unsigned char *out)
{
 if (cp < 0 || cp > WPE_TEXT_LAST ||
     (cp >= WPE_SURROGATE_FIRST && cp <= WPE_SURROGATE_LAST))
  cp = WPE_TEXT_REPLACEMENT;
 if (cp < 0x80)
 {
  out[0] = (unsigned char)cp;
  return(1);
 }
 if (cp < 0x800)
 {
  out[0] = (unsigned char)(0xC0 | (cp >> 6));
  out[1] = (unsigned char)(0x80 | (cp & 0x3F));
  return(2);
 }
 if (cp < 0x10000)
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
 * wpe_key_number - The number shown and documented for a code.
 * @c: what a key reader returned.
 *
 * What the user gains: the key tables of the manual, the key-codes view and
 * the key trace keep naming F1 as 314, as they always did.
 * Return: the number inside the key space for a key, @c for anything else.
 */
static inline int wpe_key_number(int c)
{
 if (wpe_code_is_key(c))
  return(c - WPE_KEY_BASE);
 return(c);
}

/**
 * wpe_key_unshifted - The number a key has without its Shift offset.
 * @c: what a key reader returned.
 *
 * What the user gains: a code that decides what a key does by its plain
 * form (F1 and Shift-F1, Down and Shift-Down) never takes a typed letter for
 * a key, however its code point lies against the key numbers.  The one place
 * that reduces a key by the Shift offset is here.
 * Return: -1 when @c is not one of the editor's keys, else its number
 * (WPE_KEY(n) gives n) with WPE_KEY_SHIFT_OFFSET taken off a shifted key.
 */
static inline int wpe_key_unshifted(int c)
{
 if (!wpe_code_is_key(c))
  return(-1);
 return((c - WPE_KEY_BASE) % WPE_KEY_SHIFT_OFFSET);
}

#endif
