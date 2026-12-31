/* we_codeset.c							  */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*  Which Unicode letter each byte of an 8-bit codeset is.
    See we_codeset.h. */

#include <stddef.h>

#include "we_codeset.h"

#ifdef HAVE_ICONV

#include <iconv.h>

#include "we_utf8.h"

#define CODESET_UNICODE  "UTF-8"
#define CODESET_FAILED   ((size_t)-1)
/* Room for what one byte becomes: a letter, and a mark or a shift some
   converter adds. */
#define CODESET_OUT_MAX  16

/**
 * codeset_letter - The letter one byte is.
 * @cd: the open conversion to UTF-8; @byte: the byte; @no_letter: the answer
 * for a byte that is no letter of the set, or that the converter could only
 * replace.
 */
static int codeset_letter(iconv_t cd, int byte, int no_letter)
{
 char in[1], out[CODESET_OUT_MAX];
 char *from = in, *to = out;
 size_t in_left = sizeof in, out_left = sizeof out;
 int bytes, letter, cols;

 in[0] = (char)byte;
 (void)iconv(cd, NULL, NULL, NULL, NULL);
 /* The second argument is const char ** on some systems: a void pointer
    suits both. */
 if (iconv(cd, (void *)&from, &in_left, &to, &out_left) != 0)
  return(no_letter);
 bytes = (int)(sizeof out - out_left);
 if (bytes < 1 || e_utf8_glyph_at((unsigned char *)out, bytes, &letter, &cols) != bytes)
  return(no_letter);
 if (bytes == 1)
  return((unsigned char)out[0]);
 return(letter);
}

int wpe_codeset_letters(const char *codeset, int first, int *letters, int n,
                        int no_letter)
{
 iconv_t cd;
 int i;

 if (!codeset || !*codeset)
  return(0);
 cd = iconv_open(CODESET_UNICODE, codeset);
 if (cd == (iconv_t)-1)
  return(0);
 for (i = 0; i < n; i++)
  letters[i] = codeset_letter(cd, first + i, no_letter);
 iconv_close(cd);
 return(1);
}

#else

int wpe_codeset_letters(const char *codeset, int first, int *letters, int n,
                        int no_letter)
{
 (void)codeset;
 (void)first;
 (void)letters;
 (void)n;
 (void)no_letter;
 return(0);
}

#endif
