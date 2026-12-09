/* we_synstep.c                                           */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/*
 * The classification of one character of a source row, taken out of the
 * highlighter so that the screen and a list of the symbols of a file share
 * it.  The decisions, in order and with their quirks, are those the
 * highlighter has always made; the golden colours of every language group
 * (tests/syntax_colour/golden.txt) pin them.
 */

#include <ctype.h>
#include <string.h>

#include "we_synstep.h"

/** The byte of the row at column @i, 0 outside it. A row ends in a NUL, and
    the scanner never looks past that one, so this is the same byte the
    scanner has always read, now with the bound written down. */
static int syn_at(const unsigned char *str, int len, int i)
{
 if (i < 0 || i >= len)
  return 0;
 return str[i];
}

/** A letter, a digit or an underscore: a character a name is made of. */
static int syn_is_word_char(int c)
{
 return isalnum(c) || c == '_';
}

/**
 * syn_mark_len - How many characters of @mark start at column @n of the row.
 * Used for the comment marks of a language ("/ *", "//", "(*"): the answer
 * is the mark's length when all of it is there, 0 when it is not.  Kept: the
 * first character is compared by the caller's rule, the others one by one,
 * and an empty mark never matches (it would read past its own end).
 */
static int syn_mark_len(const unsigned char *mark, const unsigned char *str,
                        int len, int n)
{
 int jj;

 if (!mark[0] || syn_at(str, len, n) != mark[0])
  return 0;
 for (jj = 1; mark[jj] && syn_at(str, len, n + jj) == mark[jj]; jj++)
  ;
 return mark[jj] ? 0 : jj;
}

/** A character as the rule's words are stored: upper case in a language that
    does not tell the case, as it is otherwise. */
static int syn_fold(const WpeSyntaxRule *cs, int c)
{
 return cs->insensitive ? toupper(c) : c;
}

/**
 * syn_word_in_list - Is the word at column @n in the sorted @list.
 * @whole: demand that the word ends there (a reserved word), not just that
 *         the list entry is a prefix of the text (a long operator).
 * Kept: the list is sorted by its first character and the search relies on it.
 */
static int syn_word_in_list(const WpeSyntaxRule *cs, unsigned char **list,
                            const unsigned char *str, int len, int n, int whole)
{
 int ii, jj;
 int first = syn_fold(cs, syn_at(str, len, n));

 if (!list)
  return 0;
 for (ii = 0; list[ii] && list[ii][0] < first; ii++)
  ;
 for (; list[ii] && list[ii][0] == first; ii++)
 {
  for (jj = 0; list[ii][jj] &&
       list[ii][jj] == syn_fold(cs, syn_at(str, len, n + jj)); jj++)
   ;
  if (list[ii][jj])
   continue;
  if (!whole)
   return 1;
  if (!isalnum(syn_at(str, len, n + jj)) && syn_at(str, len, n + jj) != '_')
   return 1;
 }
 return 0;
}

/** Does the rule's line comment mark start at column @n, as a whole word.
    Kept: a mark made of letters (REM, rem) is a comment only as a word. */
static int syn_line_comment_word(const WpeSyntaxRule *cs, const unsigned char *str,
                                 int len, int n)
{
 int kk = (int) strlen((const char *) cs->line_comment);
 int i;

 for (i = 0; i < kk; i++)
  if (syn_fold(cs, cs->line_comment[i]) != syn_fold(cs, syn_at(str, len, n + i)))
   return 0;
 return !isalnum(syn_at(str, len, n + kk)) && syn_at(str, len, n + kk) != '_';
}

/** Does a block comment begin at column @n; when it does the state moves
    into it and the answer is 1.  Kept: the column the comment began at is
    that of the last character of its begin mark. */
static int syn_open_block(const WpeSyntaxRule *cs, const unsigned char *str,
                          int len, int n, WpeSynState *st)
{
 int jj = syn_mark_len(cs->begin_comment, str, len, n);

 if (!jj)
  return 0;
 st->mcsw = WPE_SYN_MODE_BLOCK;
 st->n_bg = n + jj - 1;
 return 1;
}

/** Does a line comment begin at column @n; when it does the state moves into
    it and the answer is 1. */
static int syn_open_line(const WpeSyntaxRule *cs, const unsigned char *str,
                         int len, int n, WpeSynState *st)
{
 if (!syn_mark_len(cs->line_comment, str, len, n))
  return 0;
 st->mcsw = WPE_SYN_MODE_LINE;
 return 1;
}

/** A character inside a preprocessor line. Kept: a comment may open inside it
    and, when it closes, the line goes on as a preprocessor line again. */
static WpeSynClass syn_in_preproc(const WpeSyntaxRule *cs, const unsigned char *str,
                                  int len, int n, WpeSynState *st)
{
 if (syn_open_block(cs, str, len, n, st))
  return WPE_SYN_COMMENT;
 if (syn_open_line(cs, str, len, n, st))
  return WPE_SYN_COMMENT;
 return WPE_SYN_PREPROC;
}

/** A character inside a quoted constant; the closing quote ends it unless
    the quoting character came just before. */
static WpeSynClass syn_in_quote(int quote, WpeSynClass cls, const unsigned char *str,
                                int len, int n, WpeSynState *st)
{
 if (syn_at(str, len, n) == quote && !st->bssw)
  st->mcsw = WPE_SYN_MODE_TEXT;
 return cls;
}

/** A character inside a block comment; the end mark closes it.  Kept: a
    comment closes only after its begin mark and the end mark do not overlap
    (the "n_nd < n - n_bg" test), and an empty end mark never closes. */
static WpeSynClass syn_in_block(const WpeSyntaxRule *cs, const unsigned char *str,
                                int len, int n, int n_nd, WpeSynState *st)
{
 int jj;

 if (n_nd >= 0 && n_nd < n - st->n_bg &&
     syn_at(str, len, n) == cs->end_comment[n_nd])
 {
  for (jj = 1; jj <= n_nd && n - jj >= 0 &&
       syn_at(str, len, n - jj) == cs->end_comment[n_nd - jj]; jj++)
   ;
  if (jj > n_nd)
   st->mcsw = st->svmsw;
 }
 return WPE_SYN_COMMENT;
}

/** A letter at a place where a name may start: a line comment word, a
    reserved word, or plain text. */
static WpeSynClass syn_start_word(const WpeSyntaxRule *cs, const unsigned char *str,
                                  int len, int n, WpeSynState *st)
{
 if (n == 0 || !syn_is_word_char(syn_at(str, len, n - 1)))
 {
  if (syn_line_comment_word(cs, str, len, n))
  {
   st->mcsw = WPE_SYN_MODE_LINE;
   return WPE_SYN_COMMENT;
  }
  if (syn_word_in_list(cs, cs->reserved_word, str, len, n, 1))
  {
   st->mcsw = WPE_SYN_MODE_WORD;
   st->word = WPE_SYN_RESERVED;
   return WPE_SYN_RESERVED;
  }
 }
 return WPE_SYN_TEXT;
}

/** A character that is none of a letter, a digit or a space, with no quoted
    constant, preprocessor line or comment open: a quote, a preprocessor
    character, a comment mark, an operator or plain punctuation. */
static WpeSynClass syn_start_symbol(const WpeSyntaxRule *cs, const unsigned char *str,
                                    int len, int n, WpeSynState *st)
{
 int c = syn_at(str, len, n);
 int jj;

 if (c == cs->string_constant)
 {
  st->mcsw = WPE_SYN_MODE_STRING;
  return WPE_SYN_STRING;
 }
 if (c == cs->char_constant)
 {
  st->mcsw = WPE_SYN_MODE_CHAR;
  return WPE_SYN_CHAR;
 }
 /* Kept: the preprocessor character counts anywhere in the row, not only at
    its first non-blank as the scan to the start of a row does. */
 if (c == cs->preproc_cmd)
 {
  st->svmsw = st->mcsw = WPE_SYN_MODE_PREPROC;
  return WPE_SYN_PREPROC;
 }
 st->mcsw = WPE_SYN_MODE_TEXT;
 if (syn_open_block(cs, str, len, n, st))
  return WPE_SYN_COMMENT;
 if (syn_open_line(cs, str, len, n, st))
  return WPE_SYN_COMMENT;
 if (cs->long_operator &&
     syn_word_in_list(cs, cs->long_operator, str, len, n, 0))
 {
  st->mcsw = WPE_SYN_MODE_WORD;
  st->word = WPE_SYN_OPERATOR;
  return WPE_SYN_OPERATOR;
 }
 if (!cs->single_operator)
  return WPE_SYN_TEXT;
 for (jj = 0; cs->single_operator[jj] && c != cs->single_operator[jj]; jj++)
  ;
 return cs->single_operator[jj] ? WPE_SYN_OPERATOR : WPE_SYN_TEXT;
}

/** A character with no mode holding it: the start of a number, a word, a
    space, a symbol, or the rest of a line after the comment column. */
static WpeSynClass syn_start_token(const WpeSyntaxRule *cs, const unsigned char *str,
                                   int len, int n, WpeSynState *st)
{
 int c = syn_at(str, len, n);

 if (n >= cs->comment_column)
 {
  st->mcsw = WPE_SYN_MODE_LINE;
  return WPE_SYN_COMMENT;
 }
 if (isdigit(c))
 {
  if (n == 0 || !syn_is_word_char(syn_at(str, len, n - 1)))
  {
   st->mcsw = WPE_SYN_MODE_NUMBER;
   return WPE_SYN_NUMBER;
  }
  return WPE_SYN_TEXT;
 }
 if (isalpha(c))
  return syn_start_word(cs, str, len, n, st);
 if (isspace(c))
 {
  st->mcsw = WPE_SYN_MODE_TEXT;
  return WPE_SYN_TEXT;
 }
 return syn_start_symbol(cs, str, len, n, st);
}

/** The class the end of a row carries: a comment, a quoted constant or a
    preprocessor line still open, else text.  Nothing of the state moves. */
static WpeSynClass syn_row_end(const WpeSynState *st)
{
 if (st->mcsw == WPE_SYN_MODE_LINE || st->mcsw == WPE_SYN_MODE_BLOCK)
  return WPE_SYN_COMMENT;
 if (st->mcsw == WPE_SYN_MODE_STRING)
  return WPE_SYN_STRING;
 if (st->mcsw == WPE_SYN_MODE_CHAR)
  return WPE_SYN_CHAR;
 if (st->mcsw == WPE_SYN_MODE_PREPROC)
  return WPE_SYN_PREPROC;
 return WPE_SYN_TEXT;
}

/** The column the rule makes a comment of the rest of the row from, when the
    character there is one of the rule's special comment marks (the "C" of a
    Fortran 77 row): the state moves into a line comment. */
static void syn_special_column(const WpeSyntaxRule *cs, const unsigned char *str,
                               int len, int n, WpeSynState *st)
{
 int ii;

 if (n != cs->special_column)
  return;
 for (ii = 0; cs->special_comment[ii] &&
      cs->special_comment[ii] != toupper(syn_at(str, len, n)); ii++)
  ;
 if (cs->special_comment[ii])
  st->mcsw = WPE_SYN_MODE_LINE;
}

void e_syntax_state_start(WpeSynState *st, int mode)
{
 st->mcsw = mode;
 st->svmsw = mode == WPE_SYN_MODE_PREPROC ? WPE_SYN_MODE_PREPROC : 0;
 st->bssw = 0;
 st->n_bg = -1;
 st->word = WPE_SYN_TEXT;
}

WpeSynClass e_syntax_step(const WpeSyntaxRule *cs, const unsigned char *str,
                          int len, int n, int n_nd, WpeSynState *st)
{
 WpeSynClass cls;
 int c;

 if (n >= len)
  return syn_row_end(st);
 c = str[n];
 syn_special_column(cs, str, len, n, st);
 if (st->mcsw == WPE_SYN_MODE_WORD && syn_is_word_char(c))
  cls = st->word;
 else if (st->mcsw == WPE_SYN_MODE_LINE)
  cls = WPE_SYN_COMMENT;
 else if (st->mcsw == WPE_SYN_MODE_NUMBER && (isalnum(c) || c == '.'))
  cls = WPE_SYN_NUMBER;
 else if (st->mcsw == WPE_SYN_MODE_PREPROC)
  cls = syn_in_preproc(cs, str, len, n, st);
 else if (st->mcsw == WPE_SYN_MODE_STRING)
  cls = syn_in_quote(cs->string_constant, WPE_SYN_STRING, str, len, n, st);
 else if (st->mcsw == WPE_SYN_MODE_CHAR)
  cls = syn_in_quote(cs->char_constant, WPE_SYN_CHAR, str, len, n, st);
 else if (st->mcsw == WPE_SYN_MODE_BLOCK)
  cls = syn_in_block(cs, str, len, n, n_nd, st);
 else
  cls = syn_start_token(cs, str, len, n, st);
 /* Kept: the quoting character toggles, and any other character clears it,
    in every mode. */
 if (c == cs->quoting_char)
  st->bssw = !st->bssw;
 else
  st->bssw = 0;
 return cls;
}
