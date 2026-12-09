/* we_synstep.h                                           */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */
#ifndef WE_SYNSTEP_H
#define WE_SYNSTEP_H

#include "WeProg.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * enum WpeSynClass - What one character of a source row is, to a reader.
 *
 * The highlighter paints a class with one colour, and a list of the symbols
 * of a file reads the same classes to tell a name in code from the same
 * letters in a string or a comment.  Reserved words and operators have
 * their own classes although the editor paints both the same.
 */
typedef enum {
 WPE_SYN_TEXT,      /* anything else: names, spaces, punctuation of no class */
 WPE_SYN_RESERVED,  /* a reserved word of the language */
 WPE_SYN_OPERATOR,  /* a single or long operator */
 WPE_SYN_NUMBER,    /* a number */
 WPE_SYN_STRING,    /* inside a string constant, quotes included */
 WPE_SYN_CHAR,      /* inside a character constant, quotes included */
 WPE_SYN_COMMENT,   /* a block or line comment, marks included */
 WPE_SYN_PREPROC    /* a preprocessor line */
} WpeSynClass;

/** Values of WpeSynState.mcsw, the scanner mode carried from character to
    character and, at the end of a row, to the next row. */
#define WPE_SYN_MODE_TEXT    0  /* plain text */
#define WPE_SYN_MODE_STRING  1  /* inside a string constant */
#define WPE_SYN_MODE_CHAR    2  /* inside a character constant */
#define WPE_SYN_MODE_NUMBER  3  /* inside a number */
#define WPE_SYN_MODE_BLOCK   4  /* inside a block comment */
#define WPE_SYN_MODE_PREPROC 5  /* inside a preprocessor line */
#define WPE_SYN_MODE_WORD    6  /* inside a reserved word or long operator */
#define WPE_SYN_MODE_LINE    7  /* inside a comment to the end of the row */

/**
 * struct WpeSynState - What the scanner carries from one character to the next.
 * @mcsw:  the mode, one of WPE_SYN_MODE_*; the value a row starts with is the
 *         mode the row above ended in (the editor keeps it per row).
 * @svmsw: the mode a block comment returns to (text or preprocessor line).
 * @bssw:  the previous character was the quoting character.
 * @n_bg:  the column where the block comment began, -1 outside one.
 * @word:  the class of the word or operator in progress while @mcsw is
 *         WPE_SYN_MODE_WORD.
 */
typedef struct {
 int mcsw;
 int svmsw;
 int bssw;
 int n_bg;
 WpeSynClass word;
} WpeSynState;

/**
 * e_syntax_state_start - The state a row starts with.
 * @st:    the state to fill.
 * @mode:  the mode the row above ended in (0 for the first row).
 * Used before the first character of a row, so a comment or a string that
 * began on a row above is still one on this row.
 */
void e_syntax_state_start(WpeSynState *st, int mode);

/**
 * e_syntax_step - Classify the character at one column of a row.
 * @cs:    the language rule of the file.
 * @str:   the row's bytes; the byte at @len must be a NUL (rows end in one).
 * @len:   the row's length.
 * @n:     the column to classify; @len itself is allowed and gives the class
 *         the end of the row carries (a comment or a string still open).
 * @n_nd:  the length of the rule's end-of-comment mark minus one.
 * @st:    the carried state, advanced past @n.
 *
 * Call it for every column from 0, in order: the answer for a character
 * depends on the ones before it (a quote opens a string, a word is a
 * reserved word only from its first letter).  This is the one place that
 * decides what a character is, so what the editor paints and what a list
 * of the symbols of a file reads cannot disagree.  It reads nothing of the
 * screen and no colour; the caller maps the class to a colour.
 *
 * Return: the class of the character.
 */
WpeSynClass e_syntax_step(const WpeSyntaxRule *cs, const unsigned char *str,
                          int len, int n, int n_nd, WpeSynState *st);

#ifdef __cplusplus
}
#endif

#endif
