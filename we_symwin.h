/* we_symwin.h                                            */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */
#ifndef WE_SYMWIN_H
#define WE_SYMWIN_H

#include <stddef.h>

#include "edit.h"
#include "we_symbols.h"

/*
 * The symbols of one text window, from the moment the palette asks for them
 * until it closes.  This is the window half of the owner of "who lists the
 * symbols of a file": we_symbols.c holds the scan and the merge, which need
 * no window and are tested alone; this file reads the window's text and its
 * language rule, keeps the list for the life of the box and jumps to a
 * symbol.  It reads no key, opens no box and draws nothing: the palette
 * draws, this is data.
 */

typedef struct WpeSymbols WpeSymbols;

/** What the scan reads a text's rows through: the text and a copy of the row
    asked for last, which the scan reads at once and never keeps. */
typedef struct {
 const BUFFER *b;
 unsigned char *copy;
 size_t cap;
} WpeSymRows;

/**
 * wpe_symbols_row - Give the scan row @y of a text (the WpeSymRow of a buffer).
 * @ud: a WpeSymRows; @y: the row; @len: out, its bytes.
 *
 * What the user gets: a definition is found on the row the cursor is put on,
 * because the rows are the window's own, as the cursor counts them: a line
 * the editor broke when it read the file is two rows here.  The row is copied
 * out through the row readers, so the scan never holds a pointer into the
 * text.
 *
 * Return: the row's bytes, or NULL past the last row or with no memory.
 */
const unsigned char *wpe_symbols_row(void *ud, int y, int *len);

/** wpe_symbols_rows_free - Give back the copy wpe_symbols_row kept. */
void wpe_symbols_rows_free(WpeSymRows *r);

/**
 * wpe_symbols_scan_buffer - List the named things of a text, in one scan.
 * @b: the text, a window's or a headless buffer read the way a window's is.
 * @rule: its language; @max: the most symbols to list.
 * @out: receives the list on the heap, sized to what was found (the caller
 * frees the names with wpe_symbols_free, then the array); NULL with no memory.
 * @cut: set to 1 when the text has more than @max symbols.
 *
 * What the user gets: the palette's @ list and Show Definition read a file
 * through this one scan, so they agree on what a file defines.
 * Return: how many symbols were listed.
 */
size_t wpe_symbols_scan_buffer(const BUFFER *b, const WpeSyntaxRule *rule,
                               size_t max, WpeSymbol **out, int *cut);

/**
 * wpe_symbols_open - List the named things of a text window, at once.
 * @front: the window on top.
 *
 * What the user gets: the list the palette shows for @ is there on the first
 * draw, from the text in the window as it is now (saved or not) and the
 * window's own language rule.  No language server and no file on disk is
 * needed, and none is started.
 *
 * Return: the list, or NULL when @front is not a text window or there is no
 * memory.  Free it with wpe_symbols_close.
 */
WpeSymbols *wpe_symbols_open(FENSTER *front);

/** wpe_symbols_count - How many symbols the list holds. */
size_t wpe_symbols_count(const WpeSymbols *s);

/** wpe_symbols_at - Symbol @i of the list, in file order; NULL past the end. */
const WpeSymbol *wpe_symbols_at(const WpeSymbols *s, size_t i);

/**
 * wpe_symbols_names - The names, in the order of wpe_symbols_at.
 *
 * The array the palette ranks against what the user typed; it lives until
 * wpe_symbols_close.
 */
const char *const *wpe_symbols_names(const WpeSymbols *s);

/** wpe_symbols_cut - 1 when the file has more symbols than the list holds. */
int wpe_symbols_cut(const WpeSymbols *s);

/**
 * wpe_symbols_unlisted - Does the editor list nothing for this kind of file.
 *
 * True for a window with no language rule and for a language that defines
 * nothing the scan can name (markup, data).  The box then says so, rather
 * than that it found no definitions in this file.
 */
int wpe_symbols_unlisted(const WpeSymbols *s);

/**
 * wpe_symbols_jump - Put the cursor of window @f on symbol @i.
 * @f: the window the list was opened on, asked again by the caller.
 *
 * What the user gets: the cursor lands on the first letter of the name, by
 * its byte in the row, so a tab or an accented letter earlier in the row
 * does not move it.  An @i past the end does nothing.
 */
void wpe_symbols_jump(const WpeSymbols *s, FENSTER *f, size_t i);

/** wpe_symbols_close - Free the list; NULL is allowed. */
void wpe_symbols_close(WpeSymbols *s);

#endif
