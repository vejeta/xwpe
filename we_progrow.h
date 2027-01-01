/* we_progrow.h -- the program's unfinished line in Messages has one owner.
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   A program that prints "x = " and waits shows that half line as the last row
   of its output in Messages.  The row stays the last row of output, above the
   waiting lines, until the program ends it with a line break: a debugger's
   notice or a language server's news that arrives meanwhile lands on a row of
   its own above it, and the program's next bytes go on at the end of that same
   row.  Only we_progrow.c keeps that line, and it keeps it as text, so it
   believes the buffer only while the last row reads exactly as it. */

#ifndef WE_PROGROW_H
#define WE_PROGROW_H

#include "edit.h"

/* The program printed: @n bytes go at the end of its output in Messages.
   A line feed ends the row, a carriage return is dropped (a lone one too),
   backspace and DEL erase one whole character, a tab is the spaces to the
   next multiple of eight, the other control bytes and terminal escape
   sequences (also one that ends in a later write) show nothing, any other
   byte is typed at the end of the program's row, and a byte that does not
   fit in the width of the row starts a continuation row.  It brackets itself
   with wpe_wait_lift and wpe_wait_lay, so the waiting lines stay below it. */
void wpe_progrow_write(BUFFER *b, const char *bytes, int n);

/* The program can print no more, or another program is about to start: its
   last row is an ordinary row from now on. */
void wpe_progrow_end(void);

/* Where typed input is echoed: the end of the unfinished row.
   Return: 1 with *row and *len when the program has an unfinished row in @b,
   else 0. */
int wpe_progrow_cursor(const BUFFER *b, int *row, int *len);

/* For we_waitline.c only, from the primitives that bracket every other
   writer's append of Messages.  The unfinished row is taken out of the buffer
   when the bracket opens, so the other writer's line lands above it, and it
   is put back as the last row of output when the bracket closes. */
void wpe_progrow_aside(BUFFER *b);   /* in wpe_wait_lift, after the waiters are out */
void wpe_progrow_back(BUFFER *b);    /* in wpe_wait_lay, before the waiters go back */
/* Messages was emptied: nothing of the program's line is left to continue. */
void wpe_progrow_cleared(void);      /* in wpe_wait_messages_clear */
/* The editor's lines in Messages were wrapped again at another width. */
struct WPE_ROW_MAP;
void wpe_progrow_rows_follow(const struct WPE_ROW_MAP *m);

#endif /* WE_PROGROW_H */
