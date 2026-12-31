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

/* A letter as its number in four bytes, the highest first, with no mark of
   the byte order before it. */
#define CODESET_UNICODE       "UTF-32BE"
#define CODESET_LETTER_BYTES  4
#define CODESET_BYTE_BITS     8

/**
 * codeset_letter - The letter one byte is.
 * @cd: the open conversion to Unicode; @byte: the byte; @no_letter: the answer
 * for a byte that is no letter of the set, or that the converter could only
 * replace.
 */
static int codeset_letter(iconv_t cd, int byte, int no_letter)
{
 char in[1];
 unsigned char out[CODESET_LETTER_BYTES];
 char *from = in, *to = (char *)out;
 size_t in_left = sizeof in, out_left = sizeof out;
 int i, letter = 0;

 in[0] = (char)byte;
 (void)iconv(cd, NULL, NULL, NULL, NULL);
 /* The second argument is const char ** on some systems: a void pointer
    suits both. */
 if (iconv(cd, (void *)&from, &in_left, &to, &out_left) != 0 || out_left != 0)
  return(no_letter);
 for (i = 0; i < CODESET_LETTER_BYTES; i++)
  letter = (letter << CODESET_BYTE_BITS) | out[i];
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
