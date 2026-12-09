/* we_symbols.h                                           */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */
#ifndef WE_SYMBOLS_H
#define WE_SYMBOLS_H

#include <stddef.h>

#include "WeProg.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The most symbols a scan lists; past it the list is cut and says so. */
#define WPE_SYMBOLS_MAX 2000

/**
 * struct WpeSymbol - One named thing the scan found in a file.
 * @name: the name as the file spells it, qualified parts included
 *        ("Foo::Bar", "TObj.Hello"); owned by the list, freed by
 *        wpe_symbols_free.
 * @line: 0-based row of the name.
 * @col:  byte column of the name's last part ("Bar" of "Foo::Bar"), so a
 *        jump lands on the part the user typed.
 * @tail: offset in @name of that last part (0 for a plain name).
 * @kind: a static word for the list ("class", "function", "macro", ...).
 */
typedef struct {
 char *name;
 int line;
 int col;
 int tail;
 const char *kind;
} WpeSymbol;

/** A row of the text for the scan: its bytes (not NUL ended) and its length;
    NULL when there is no such row. */
typedef const unsigned char *(*WpeSymRow)(void *ud, int y, int *len);

/** Bits of wpe_symbols_switches: what kind of language a rule describes,
    read from its reserved words and operators, never from a file name. */
#define WPE_SYMBOLS_SW_F 1  /* the language has a function word */
#define WPE_SYMBOLS_SW_T 2  /* functions are written type first */
#define WPE_SYMBOLS_SW_A 4  /* declarations end in the name */

/**
 * wpe_symbols_scan - List the named things of a text, from its language rule.
 * @rule: the syntax rule of the file (the one the highlighter reads).
 * @row:  callback that gives row y of the text.
 * @ud:   its argument.
 * @rows: how many rows the text has.
 * @out:  receives up to @max symbols, sorted by line then column.
 * @max:  size of @out.
 * @cut:  set to 1 when more symbols were found than @max, else 0 (may be NULL).
 *
 * What the user gets: the list the palette shows for `@` at once, with no
 * language server, for every language the editor highlights.  It reads code
 * only: a word in a comment or a string is never a name.  It names no
 * language: what it knows of one it reads from the rule.
 *
 * Return: the number of symbols written; free them with wpe_symbols_free.
 */
size_t wpe_symbols_scan(const WpeSyntaxRule *rule, WpeSymRow row, void *ud,
                        int rows, WpeSymbol *out, size_t max, int *cut);

/** wpe_symbols_free - Give back the names of @n symbols of a scan. */
void wpe_symbols_free(WpeSymbol *syms, size_t n);

/**
 * wpe_symbols_switches - Which of the three language switches a rule has.
 * Return: a mask of WPE_SYMBOLS_SW_F, _T and _A.
 */
unsigned wpe_symbols_switches(const WpeSyntaxRule *rule);

/**
 * wpe_symbols_kindless - Does this language define nothing the scan can name.
 *
 * True for a rule that reserves none of the words that introduce a named
 * thing and has no preprocessor character: a markup or data language.  The
 * box then says the editor finds no definitions in this kind of file, rather
 * than that it found none in this file.
 */
int wpe_symbols_kindless(const WpeSyntaxRule *rule);

#ifdef __cplusplus
}
#endif

#endif
