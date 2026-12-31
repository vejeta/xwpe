/* we_codeset.h							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  Which Unicode letter each byte of an 8-bit codeset is.
 *
 *  The C library's btowc() gives a wchar_t, and only glibc and musl promise
 *  that a wchar_t is Unicode in every locale.  On macOS and the BSDs it is the
 *  byte itself in an 8-bit locale, so the letter has to be asked of iconv.
 */

#ifndef WE_CODESET_H
#define WE_CODESET_H

/**
 * wpe_codeset_letters - Which letter each byte of an 8-bit codeset is.
 * @codeset: its name, as nl_langinfo(CODESET) gives it; @first: the first
 *   byte asked for; @letters: receives @n code points, one a byte;
 *   @no_letter: what a byte the set gives no letter gets.
 *
 * What the user gets: a letter typed in a KOI8-R or an ISO-8859-15 terminal
 * is that letter in his file on every system.
 * Return: 1, or 0 with @letters untouched when the system cannot convert from
 * @codeset.
 */
int wpe_codeset_letters(const char *codeset, int first, int *letters, int n,
                        int no_letter);

#endif
