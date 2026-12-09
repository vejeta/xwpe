/* we_progn.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "WeExpArr.h"
#include "we_buffer.h"
#include "we_rowread.h"
#include "we_synstep.h"
#include "we_symbols.h"
#include "we_lineend.h"

#undef TESTSDEF

#ifdef PROG
#include "makro.h"

extern struct dirfile *e_p_get_var(char *string);
extern char *e_p_msg[];

#define FRB1 s->fb->cr.fb  /*  key words etc  */
#define FRB2 s->fb->ck.fb  /*  constants           */
#define FRB3 s->fb->cp.fb  /*  pre-processor A.     */
#define FRB4 s->fb->cc.fb  /*  comments           */
#define FRB5 s->fb->ct.fb  /*  text                 */

#define iscase(s) ( (!strncmp(s, "case", 4) && !isalnum1(*(s+4)))	      \
		 || (!strncmp(s, "default", 7) && !isalnum1(*(s+7))) )
#define isstatus(s) ( !strncmp(s, "private:", 8) || !strncmp(s, "public:", 7) \
                 || !strncmp(s, "protected:", 10) )
#define iscop(c) ( c == '<' || c == '>' || c == '+' || c == '-' ||    \
		   c == '/' || c == '*' || c == '%' || c == '=' ||    \
		   c == '|' || c == '&' || c == '!' || c == ':' ||    \
		   c == '?' || c == '.' )

/**
 * e_mk_col - The colour the highlighter paints one column of a row with.
 * Used for every character of a source row on the screen: the class of the
 * character comes from e_syntax_step, the one place that reads the language,
 * and this only picks the colour of the window for it.  Called for each
 * column in order from column 0 (the catch-up to a scrolled window
 * included), because the answer depends on what came before.
 *
 * Reserved words and operators share one colour here although the step tells
 * them apart.
 * @s: the screen whose colour table is used.
 * @str, @len: the row's bytes (ending in a NUL) and length.
 * @n: the column; the row's length is allowed and gives the colour of what
 *     is still open at the end of the row.
 * @cs: the language rule.  @n_nd: length of its end-of-comment mark minus one.
 * @st: the scanner state, advanced.
 * Return: the colour attribute.
 */
static int e_mk_col(SCHIRM *s, const unsigned char *str, int len, int n,
                    const WpeSyntaxRule *cs, int n_nd, WpeSynState *st)
{
 WpeSynClass cls = e_syntax_step(cs, str, len, n, n_nd, st);

 switch (cls)
 {
 case WPE_SYN_RESERVED:
 case WPE_SYN_OPERATOR:
  return FRB1;
 case WPE_SYN_NUMBER:
 case WPE_SYN_STRING:
 case WPE_SYN_CHAR:
  return FRB2;
 case WPE_SYN_PREPROC:
  return FRB3;
 case WPE_SYN_COMMENT:
  return FRB4;
 default:
  return FRB5;
 }
}

int e_scfbol(int n, int mcsw, const unsigned char *str, WpeSyntaxRule *cs)
{
 int bssw = 0, svmsw = 0, nla = 0, i, j;

 for (i = 0; i < n && isspace(str[i]); i++)
  ;
 if (mcsw == 5)
  svmsw = 5;
 else if (mcsw == 0 && str[i] == cs->preproc_cmd)
 {
  svmsw = mcsw = 5;
  i++;
 }
 for (; i < n; i++)
 {
  if (i == cs->special_column)
   return(0);
  else if (mcsw == 4)
  {
   if (str[i] == cs->end_comment[0])
   {
    for (j = 1; cs->end_comment[j] && str[i+j] == cs->end_comment[j]; j++)
     ;
    if (!cs->end_comment[j])
    {
     i += (j-1);
     mcsw = svmsw;
    }
   }
  }
  else if (mcsw == 1)
  {
   if (str[i] == cs->string_constant && !bssw)
    mcsw = svmsw;
  }
  else if (str[i] == cs->string_constant && !bssw)
   mcsw = 1;
  else
  {
   if (str[i] == cs->line_comment[0])
   {
    for (j = 1; cs->line_comment[j] && str[i+j] == cs->line_comment[j]; j++)
     ;
    if (!cs->line_comment[j])
     return(0);
   }
   if (str[i] == cs->begin_comment[0])
   {
    for (j = 1; cs->begin_comment[j] && str[i+j] == cs->begin_comment[j]; j++)
     ;
    if (!cs->begin_comment[j])
     mcsw = 4;
    i += (j-1);
   }
  }
  if (str[i] == cs->quoting_char)
   bssw = !bssw;
  else
   bssw = 0;
 }
 return ((mcsw == 4 || (bssw && n > 0 && str[n-1] == cs->continue_char) ||
   nla ||  cs->continue_column >= 0 ) ? mcsw : 0);
}

int e_sc_all(FENSTER *f, int sw)
{
 int i;

 if (!WpeIsProg() || !WpeIsXwin())
  return(0);
 if (!sw)
 {
  for (i = 0; i <= f->ed->mxedt; i++)
  if (f->ed->f[i]->c_sw)
  {
   FREE(f->ed->f[i]->c_sw);
   f->ed->f[i]->c_sw = NULL;
  }
 }
 else
 {
  for (i = 0; i <= f->ed->mxedt; i++)
  {
   if (f->ed->f[i]->c_sw)
    FREE(f->ed->f[i]->c_sw);
   e_add_synt_tl(f->ed->f[i]->datnam, f->ed->f[i]);
   if (f->ed->f[i]->c_st)
   {
    if (f->ed->f[i]->c_sw)
     FREE(f->ed->f[i]->c_sw);
    f->ed->f[i]->c_sw = e_sc_txt(NULL, e_window_text(f->ed->f[i]));
   }
  }
 }
 e_rep_win_tree(f->ed);
 return(0);
}

int e_program_opt(FENSTER *f)
{
 int ret, sw = f->ed->edopt & ED_SYNTAX_HIGHLIGHT ? 1 : 0;
 W_OPTSTR *o = e_init_opt_kst(f);

 if (!o) return(-1);
 o->xa = 17;  o->ya = 4;  o->xe = 59;  o->ye = 18;
 o->bgsw = AltO;
 o->name = "Programming-Options";
 o->crsw = AltO;
 e_add_txtstr(21, 2, "Screen:", o);
 e_add_txtstr(4, 2, "Stop at", o);
 e_add_sswstr(5, 3, 0, AltE, f->ed->edopt & ED_ERRORS_STOP_AT ? 1 : 0,
   "Errors  ", o);
 e_add_sswstr(5, 4, 0, AltM, f->ed->edopt & ED_MESSAGES_STOP_AT ? 1 : 0,
   "Messages", o);
 e_add_sswstr(22, 3, 0, AltD, f->ed->edopt & ED_SYNTAX_HIGHLIGHT ? 1 : 0,
   "Diff. Colors", o);
 e_add_wrstr(4, 6, 4, 7, 35, WPE_PATH_FIELD_MAX, 1, AltX, "EXecution-Directory:",
   e_prog.exedir, NULL, o);
 e_add_wrstr(4, 9, 4, 10, 35, WPE_PATH_FIELD_MAX, 0, AltS, "System-Include-Path:",
   e_prog.sys_include, NULL, o);
 e_add_bttstr(10, 12, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(26, 12, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC)
 {
  /* Only a value he changed is his: OK on a folder's value cut to the
     field's room approves nothing. */
  if (!e_prog.exedir || strcmp(e_prog.exedir, o->wstr[0]->txt) != 0)
   e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "Exedir", o->wstr[0]->txt);
  if (!e_prog.sys_include || strcmp(e_prog.sys_include, o->wstr[1]->txt) != 0)
   e_opt_value_typed(E_OPT_SCOPE_PROGRAMMING, "IncludePath", o->wstr[1]->txt);
  if (e_prog.exedir)
   FREE(e_prog.exedir);
  e_prog.exedir = WpeStrdup(o->wstr[0]->txt);
  if (e_prog.sys_include)
   FREE(e_prog.sys_include);
  e_prog.sys_include = WpeStrdup(o->wstr[1]->txt);
  f->ed->edopt = (f->ed->edopt & ~ED_PROGRAMMING_OPTIONS) +
    (o->sstr[0]->num ? ED_ERRORS_STOP_AT : 0) +
    (o->sstr[1]->num ? ED_MESSAGES_STOP_AT : 0) +
    (o->sstr[2]->num ? ED_SYNTAX_HIGHLIGHT : 0);
  if (sw != o->sstr[2]->num)
   e_sc_all(f, o->sstr[2]->num);
 }
 freeostr(o);
 return(0);
}

/**
 * e_syntax_row_continues - Whether row @y of a window starts in the state the
 * row above leaves it in.
 * @b: the text of a window whose file has syntax colours (b->f->c_st).
 *
 * Some languages mark a continued statement by a character in one column of
 * the next row (Fortran, column 6): a row with a blank there starts afresh,
 * and the colours of a long string or comment do not run into it.  A row
 * shorter than that column has no blank there and carries the state, as it
 * always did.  A language with no such column always carries it.
 * Return: 1 when the row carries the state of the row above, 0 when it
 * starts afresh.
 */
int e_syntax_row_continues(const BUFFER *b, int y)
{
 int column = b->f->c_st->continue_column;

 if (column < 0)
  return 1;
 return !isspace(wpe_row_byte(b, y, column));
}

/**
 * e_syntax_row_leaves - The syntax state row @y hands to the next row, given
 * the state @state it starts in.
 * @b: the text of a window whose file has syntax colours (b->f->c_st).
 *
 * The colours of a window are one state per row: whether it starts inside a
 * comment, a string or a directive.  This is the one step that turns the
 * state a row starts in into the state it leaves, so the colours of a whole
 * text and the colours of the rows an edit touched are the same.
 */
int e_syntax_row_leaves(const BUFFER *b, int y, int state)
{
 return e_scfbol(wpe_row_len(b, y), state, wpe_row_bytes(b, y, NULL), b->f->c_st);
}

int e_sc_nw_txt(int y, BUFFER *b, int sw)
{
 int i, out;

 if (sw < 0)
 {
  out = b->f->c_sw[y+1];
  for (i = y+1; i < b->mxlines; i++)
   b->f->c_sw[i] = b->f->c_sw[i+1];
  if (out == b->f->c_sw[y])
   return(0);
 }
 else if (sw > 0)
  for (i = b->mxlines-1; i > y; i--)
   b->f->c_sw[i] = b->f->c_sw[i-1];

 if (b->f->c_st->continue_column < 0)
 {
  for (i = y; i < b->mxlines-1; i++)
  {
   if ((out = e_syntax_row_leaves(b, i, b->f->c_sw[i])) == b->f->c_sw[i+1])
    break;
   else
    b->f->c_sw[i+1] = out;
  }
 }
 else
 {
  if (y != 0) /* Quick fix to continue line check - Dennis */
  {
   if (e_syntax_row_continues(b, y))
    b->f->c_sw[y] = e_syntax_row_leaves(b, y-1, b->f->c_sw[y-1]);
   else
    b->f->c_sw[y] = 0;
   for (i = y; i < b->mxlines-1; i++)
   {
    if (e_syntax_row_continues(b, i+1))
     out = e_syntax_row_leaves(b, i, b->f->c_sw[i]);
    else
     out = 0;
    if (out == b->f->c_sw[i+1])
     break;
    else
     b->f->c_sw[i+1] = out;
   }
  }
 }
 return(0);
}

int *e_sc_txt(int *c_sw, BUFFER *b)
{
 int i;

 if (!c_sw)
  c_sw = MALLOC(b->mx.y * sizeof(int));
 c_sw[0] = 0;
 if (b->f->c_st->continue_column < 0)
 {
  for (i = 0; i < b->mxlines-1; i++)
   c_sw[i+1] = e_syntax_row_leaves(b, i, c_sw[i]);
 }
 else
 {
  for (i = 0; i < b->mxlines-1; i++)
  {
   if (e_syntax_row_continues(b, i+1))
    c_sw[i+1] = e_syntax_row_leaves(b, i, c_sw[i]);
   else
    c_sw[i+1] = 0;
  }
 }
 return(c_sw);
}

/*       Writing of a line (content of a screen)      */
#ifdef DEBUGGER
/* Draw line y's end-of-line LSP inlay hints (inferred types, and -- for a
   worksheet -- the evaluation result of each line), if the overlay is on,
   starting at display column *jp -- a small gap, then the hint text as a padded
   "pill" in a distinct chip attribute -- clamped to the window's right edge;
   advances *jp.  No-op unless a
   language server is attached and the overlay is on (Alt-Q Y, or automatic for a
   worksheet).  ASCII hint labels (Scala types/results are ASCII); see
   e_lsp_inlay_eol_text.  Non-static: both editor line painters call it --
   e_pr_c_line (syntax-on) here and e_pr_line (syntax-off) in we_wind.c -- so
   hints show either way. */
/* Put one inlay cell at window column *jp (advancing it) if it still fits before
   the window's right edge `limit`; a no-op past the edge.  Keeps e_pr_inlay_eol
   reading as prose -- separator, padding, text, padding -- instead of repeating
   the clamp + coordinate arithmetic at every step. */
static void e_inlay_put_cell(int sx, int sy, int *jp, int limit,
                             unsigned char ch, int attr)
{
 if (*jp >= limit)
  return;
 e_pr_char(sx + *jp, sy, ch, attr);
 (*jp)++;
}

void e_pr_inlay_eol(FENSTER *f, int y, int *jp, int frb)
{
 extern int e_lsp_inlay_active_for(FENSTER *f);
 extern const char *e_lsp_inlay_eol_text(int y);
 extern int e_lsp_inlay_color(SCHIRM *s, int base);
 SCHIRM *s = e_window_screen(f);
 const char *hint;
 int j = *jp, limit = NUM_COLS_ON_SCREEN + s->c.x - 1, attr;
 int sx = f->a.x - s->c.x + 1, sy = y - s->c.y + f->a.y + 1;

 if (!e_lsp_inlay_active_for(f))
  return;
 hint = e_lsp_inlay_eol_text(y);
 if (!hint || !*hint)
  return;
 attr = e_lsp_inlay_color(s, frb);
 /* One plain gap (the line's own colour) separates the code from the hint; then
    the hint is a padded "pill" -- a leading space, the text, a trailing space --
    all in the chip attribute, so it reads as a distinct badge. */
 e_inlay_put_cell(sx, sy, &j, limit, ' ', frb);           /* separator */
 e_inlay_put_cell(sx, sy, &j, limit, ' ', attr);          /* pill: left pad */
 for (; *hint; hint++)
  e_inlay_put_cell(sx, sy, &j, limit, (unsigned char) *hint, attr);
 e_inlay_put_cell(sx, sy, &j, limit, ' ', attr);          /* pill: right pad */
 *jp = j;
}
#endif

void e_pr_c_line(int y, FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int i, j, k, frb = 0;
 WpeSynState syn;
 int n_nd = strlen((const char *) f->c_st->end_comment)-1;
#ifdef DEBUGGER
 int fsw = 0;
 int hollow = 0;   /* the breakpoint on this line is not confirmed yet */
 /* Inline LSP decorations: recolor cells inside a problem's range (errors red,
    warnings amber) or a document-highlight span (found-word colour).  The
    per-line gate keeps the per-character query (e_lsp_decor_attr_at) free of any
    path work; both are no-ops unless a language server is attached to f. */
 extern int e_lsp_decor_active_for(FENSTER *f);
 extern int e_lsp_decor_attr_at(SCHIRM *s, int y, int x, int base);
 int diag_on = e_lsp_decor_active_for(f);
#endif

 for (i = j = 0; j < s->c.x && i < wpe_row_len(b, y); j++, i++)
 {
  unsigned char uc = (unsigned char) wpe_row_byte(b, y, i);
  if (uc == WPE_TAB)
   j += (f->ed->tabn - j % f->ed->tabn - 1);
#ifdef UNIX
  else if (uc < ' ')
   j++;
  else if (uc >= 0xC0 && uc < 0xFE)
  {
   int cp, cw, nb = wpe_row_glyph_at(b, y, i, &cp, &cw);
   j += cw - 1;
   i += nb - 1;
  }
#endif
 }
 if (j > s->c.x)
  i--;
 e_syntax_state_start(&syn, f->c_sw[y]);
 for (k = 0; k < i; k++)
  frb = e_mk_col(s, wpe_row_bytes(b, y, NULL), wpe_row_len(b, y), k, f->c_st, n_nd, &syn);
#ifdef DEBUGGER
 for (j = 1; j <= s->brp[0]; j++)
  if (s->brp[j] == y)
  {
   fsw = 1;
   break;
  }
 if (fsw)
  hollow = e_d_brk_drawn_hollow(f->datnam, y + 1);
 for (j = s->c.x; i < wpe_row_len(b, y) && j < NUM_COLS_ON_SCREEN_SAFE + s->c.x - 1; i++, j++)
 {
  frb = e_mk_col(s, wpe_row_bytes(b, y, NULL), wpe_row_len(b, y), i, f->c_st, n_nd, &syn);
  if ( y == s->da.y && i >= s->da.x && i < s->de.x )
   frb = s->fb->dy.fb;
  else if (fsw && hollow)
   frb = s->fb->du.fb;
  else if (fsw)
   frb = s->fb->db.fb;
  else if ( y == s->fa.y && i >= s->fa.x && i < s->fe.x )
   frb = s->fb->ek.fb;
#else
 for (j = s->c.x; i < wpe_row_len(b, y) && j < NUM_COLS_ON_SCREEN_SAFE + s->c.x - 1; i++, j++)
 {
  frb = e_mk_col(s, wpe_row_bytes(b, y, NULL), wpe_row_len(b, y), i, f->c_st, n_nd, &syn);
  if ( y == s->fa.y && i >= s->fa.x && i < s->fe.x )
   frb = s->fb->ek.fb;
#endif
  else if ((y < s->mark_end.y && ( y > s->mark_begin.y ||
           (y == s->mark_begin.y && i >= s->mark_begin.x))) ||
           (y == s->mark_end.y && i < s->mark_end.x && ( y > s->mark_begin.y ||
           (y == s->mark_begin.y && i >= s->mark_begin.x))))
   frb = s->fb->ez.fb;
#ifdef DEBUGGER
  if (diag_on)
   frb = e_lsp_decor_attr_at(s, y, i, frb);  /* recolor LSP problem/highlight cells */
#endif
  if (wpe_row_byte(b, y, i) == WPE_TAB)
   for (k = f->ed->tabn - j % f->ed->tabn;
     k > 1 && j < NUM_COLS_ON_SCREEN + s->c.x - 2; k--, j++)
    e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1, ' ', frb);
#ifdef UNIX
  else if (wpe_row_byte(b, y, i) < ' ')
  {
   e_pr_char(f->a.x - s->c.x + j +1, y - s->c.y + f->a.y + 1, '^', frb);
   if (++j >= NUM_COLS_ON_SCREEN + s->c.x - 1)
    return;
  }
#endif
  if (wpe_row_byte(b, y, i) == WPE_TAB)
   e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,                  ' ', frb);
#ifdef UNIX
  else if (wpe_row_byte(b, y, i) < ' ' && j < NUM_COLS_ON_SCREEN + s->c.x - 1)
   e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
     wpe_row_byte(b, y, i) + 'A' - 1, frb);
#endif
  else
  {
   unsigned char uc = (unsigned char) wpe_row_byte(b, y, i);
   if (uc >= 0xC0 && uc < 0xFE)
   {
    /* UTF-8 lead byte: one glyph, the bytes the keys step over */
    int wc, cw;
    int nb = wpe_row_glyph_at(b, y, i, &wc, &cw);
    if (wc != 0)
    {
     int sx = f->a.x - s->c.x + j + 1;
     int sy = y - s->c.y + f->a.y + 1;
     j += e_put_wide_cell(sx, sy, wc, cw, frb,
                          j + 1 < NUM_COLS_ON_SCREEN + s->c.x - 1);
    }
    else
     e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
       '?', frb);
    i += nb - 1;
   }
   else
    e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
      wpe_row_byte(b, y, i), frb);
  }
 }

 frb = e_mk_col(s, wpe_row_bytes(b, y, NULL), wpe_row_len(b, y), i, f->c_st, n_nd, &syn);

 if ((i == wpe_row_len(b, y)) && (f->ed->edopt & ED_SHOW_ENDMARKS) &&
   (DTMD_ISMARKABLE(f->dtmd)) && (j < NUM_COLS_ON_SCREEN_SAFE + s->c.x - 1))
 {
  if ((y < s->mark_end.y && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) ||
    (y == s->mark_end.y && i < s->mark_end.x && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) )
  {
   if (wpe_row_ends_line(b, y))
    e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
      PWR, s->fb->ez.fb);
   else
    e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
      PNL, s->fb->ez.fb);
  }
  else
  {
   if (wpe_row_ends_line(b, y))
     e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
       PWR, frb);
   else
    e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1,
      PNL, frb);
  }
  j++;
 }
#ifdef DEBUGGER
 if (i == wpe_row_len(b, y))       /* whole line fit -> room for EOL inlay hints */
  e_pr_inlay_eol(f, y, &j, frb);
#endif
 for (; j < NUM_COLS_ON_SCREEN + s->c.x - 1; j++)
  e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1, ' ', frb);
}

int e_add_synt_tl(char *filename, FENSTER *f)
{
 f->c_st = NULL;
 f->c_sw = NULL;
 f->c_st = (WpeSyntaxRule *) e_syntax_rule_for_file(filename);
 if (f->c_st && (f->ed->edopt & ED_SYNTAX_HIGHLIGHT))
  f->c_sw = MALLOC(e_window_text(f)->mx.y*sizeof(int));
 return(0);
}

/**
 * e_aopen_in_folder - Make "folder/name" for one element of the include path.
 * @out/@n: receive the path; @folder/@dlen: the element, not terminated;
 * @name: the file to look for.
 *
 * Return: 0, or -1 when the path does not fit: an include folder an option
 * file made long is skipped, never cut to a path of another file.
 */
static int e_aopen_in_folder(char *out, size_t n, const char *folder, size_t dlen,
 const char *name)
{
 /* The folder is an exact slice of the path list: its byte count is kept. */
 if (wpe_fmt_whole(out, n, "%.*s/%s", (int)dlen, folder, name) != WPE_FMT_OK)
  return(-1);
 return(0);
}

/* Has the search in progress told the user about an include folder that is
   too long?  A definition can lead through many headers, and every one of
   them that is not found would otherwise raise the same box again. */
static int e_aopen_said_too_long;

/**
 * e_aopen_say_too_long - Tell the user an include folder was too long to try.
 *
 * Shown when the file was not found and an element of the include path was
 * skipped, so "not found" is not taken to mean the file is absent.  Said
 * once for the whole search (e_show_nm_f clears it), not once per header.
 */
static void e_aopen_say_too_long(void)
{
 char msg[WPE_PATH_MSG_MAX];

 if (e_aopen_said_too_long)
  return;
 e_aopen_said_too_long = 1;
 wpe_path_say_too_long(msg, sizeof msg, "include folder");
 e_error(msg, 0, WpeEditor->fb);
}

/**
 * e_aopen_stream - Open one candidate source of the definition search.
 * @name: the file as written or joined to an include folder.
 * Return: a stream over the file, or NULL for a name that cannot be read.
 *
 * What the user gets: Show Definition passes over a name that is not a file
 * it may read (missing, a pipe, a device, the terminal) and tries the next
 * one, never waiting on it and never reading the user's keys from it.  The
 * search says nothing about a candidate, so a refusal is only "not this one".
 */
static FILE *e_aopen_stream(const char *name)
{
 WpeReadAsk ask = WPE_READ_ASK_SCAN("source");
 WpeReadOutcome o;

 return(wpe_read_stream_open(name, &ask, &o));
}

struct dirfile *e_c_add_df(char *str, struct dirfile *df)
{
 if (df == NULL)
 {
  df = MALLOC(sizeof(struct dirfile));
  df->anz = 0;
  df->name = MALLOC(sizeof(char*));
 }
 df->anz++;
 df->name = REALLOC(df->name, df->anz * sizeof(char*));
 df->name[df->anz-1] = MALLOC((strlen(str)+1) * sizeof(char));
 strcpy(df->name[df->anz-1], str);
 return(df);
}

/**
 * e_find_def_found - Hand back the path of the file a definition was found in.
 * @file: the caller's buffer of WPE_PATH_SIZE bytes; @startfile: the path.
 *
 * Every path that gets here fits (a name from a window or an include line is
 * short, an include folder joined with it was checked by e_aopen); a path
 * that did not would leave @file empty rather than a cut path.
 */
static void e_find_def_found(char *file, const char *startfile)
{
 if (wpe_path_copy(file, WPE_PATH_SIZE, startfile) != 0)
  file[0] = '\0';
}

/** The ways the definition search finds the source of a name; an #include line
    gives the mode as their sum: between quotes the name is looked for as an
    open window, then as written, then in the include folders; between angle
    brackets only in the include folders. */
#define E_DEF_BY_WINDOW 1
#define E_DEF_BY_NAME 2
#define E_DEF_BY_FOLDER 4
#define E_DEF_MODE_QUOTED (E_DEF_BY_WINDOW | E_DEF_BY_NAME | E_DEF_BY_FOLDER)
#define E_DEF_MODE_SYSTEM E_DEF_BY_FOLDER

/** The most definitions one file may give the search: a header of macros can
    hold far more than the palette's list shows.  A file with more says so. */
#define E_DEF_SYMBOLS_MAX 200000

/** The size of the first list the scan of a file asks for; a list that is cut
    is asked again with room for four times as many, up to the most. */
#define E_DEF_SYMBOLS_FIRST 256
#define E_DEF_SYMBOLS_GROWTH 4

/** The file name whose extension names the rule a file with no rule of its
    own is read with: the editor's own language, as the old search read all. */
#define E_DEF_FALLBACK_NAME "x.c"

/** The rows of one window the definition search reads: its text and a copy of
    the row asked for last, which is read at once and not kept. */
typedef struct {
 const BUFFER *b;
 unsigned char *copy;
 size_t cap;
} E_DEF_ROWS;

/**
 * e_def_row - Give the scan row @y of a window (the WpeSymRow of the search).
 * Return: the row's bytes and, in @len, their count; NULL past the last row.
 *
 * Rows are the window's own, as the cursor counts them: a line the editor
 * broke when it read the file is two rows here, and a definition is found on
 * the row the cursor is put on.
 */
static const unsigned char *e_def_row(void *ud, int y, int *len)
{
 E_DEF_ROWS *r = ud;
 unsigned char *grown;
 int n;

 if (!wpe_row_has(r->b, y))
  return NULL;
 n = wpe_row_len(r->b, y);
 if ((size_t) n + 1 > r->cap)
 {
  grown = REALLOC(r->copy, (size_t) n + 1);
  if (!grown)
   return NULL;
  r->copy = grown;
  r->cap = (size_t) n + 1;
 }
 *len = wpe_row_copy(r->b, y, 0, r->copy, n);
 return r->copy;
}

/** Give back what e_def_row kept. */
static void e_def_rows_free(E_DEF_ROWS *r)
{
 FREE(r->copy);
 r->copy = NULL;
 r->cap = 0;
}

/**
 * e_def_list - Scan the rows for every definition they hold.
 * @rule: the language; @rows/@nrows: the text; @out: receives the array (the
 * caller frees the names with wpe_symbols_free, then the array); @cut: set to
 * 1 when the file has more than E_DEF_SYMBOLS_MAX definitions.
 *
 * What the user gets: a file with a handful of definitions costs a handful of
 * entries, not the room for the largest header; a file past the most is read
 * up to it and says so.
 * Return: the number of definitions; @out is NULL when there is no memory.
 */
static size_t e_def_list(const WpeSyntaxRule *rule, E_DEF_ROWS *rows, int nrows,
                         WpeSymbol **out, int *cut)
{
 size_t cap = E_DEF_SYMBOLS_FIRST, count;
 WpeSymbol *syms;

 *cut = 0;
 for (;;)
 {
  syms = MALLOC(cap * sizeof *syms);
  *out = syms;
  if (!syms)
   return 0;
  count = wpe_symbols_scan(rule, e_def_row, rows, nrows, syms, cap, cut);
  if (!*cut || cap >= E_DEF_SYMBOLS_MAX)
   return count;
  wpe_symbols_free(syms, count);
  FREE(syms);
  cap *= E_DEF_SYMBOLS_GROWTH;
  if (cap > E_DEF_SYMBOLS_MAX)
   cap = E_DEF_SYMBOLS_MAX;
 }
}

/**
 * e_syntax_rule_for_file - The syntax rule the editor reads a file with.
 * @filename: a path or a title; its last extension is looked up in the
 * syntax definitions (the last rule that lists it wins).
 *
 * What the user gets: the same colours and the same list of definitions for a
 * file, whichever way it was opened, because the highlighter, Show Definition
 * and the palette's @ list all ask this one function.
 * Return: the rule, or NULL when the file has no extension or none matches.
 */
const WpeSyntaxRule *e_syntax_rule_for_file(const char *filename)
{
 const WpeSyntaxRule *rule = NULL;
 const char *ext;
 int i, k;

 if (!WpeSyntaxDef || !filename)
  return NULL;
 ext = strrchr(filename, '.');
 if (!ext)
  return NULL;
 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++)
 {
  for (k = 0; k < WpeExpArrayGetSize(WpeSyntaxDef[i]->extension); k++)
  {
   if (!strcmp(ext, WpeSyntaxDef[i]->extension[k]))
    rule = WpeSyntaxDef[i]->syntax_rule;
  }
 }
 return rule;
}

/** Does the scan's name @s answer the asked @name: the whole name, or its
    last part ("get" for "K::get"), by equality. */
static int e_def_name_is(const WpeSymbol *s, const char *name)
{
 return strcmp(s->name, name) == 0 || strcmp(s->name + s->tail, name) == 0;
}

/** Track a block comment across rows: given whether one is running at the
    start of @row, return whether one is still running at its end. */
static int e_def_comment_after(const unsigned char *row, int len, int inside)
{
 int i;

 for (i = 0; i + 1 < len; i++)
 {
  if (!inside && row[i] == '/' && row[i + 1] == '*')
  {
   inside = 1;
   i++;
  }
  else if (inside && row[i] == '*' && row[i + 1] == '/')
  {
   inside = 0;
   i++;
  }
 }
 return inside;
}

/** Skip blanks of @row from @i; return the new index. */
static int e_def_blanks(const unsigned char *row, int len, int i)
{
 while (i < len && (row[i] == ' ' || row[i] == '\t'))
  i++;
 return i;
}

/**
 * e_def_include_on - Read an #include line.
 * @row, @len: the row.
 * @out, @n: receive the file name, NUL ended.
 * @mode: receives the e_aopen mode: 7 for "name", 4 for <name>.
 *
 * Which files the search reads is about the C preprocessor, whatever the
 * language of the file that holds the line.
 * Return: 1 for an #include line whose name fits, else 0.
 */
static int e_def_include_on(const unsigned char *row, int len, char *out, size_t n,
                            int *mode)
{
 static const char word[] = "include";
 int i = e_def_blanks(row, len, 0);
 int from, end_mark;

 if (i >= len || row[i] != '#')
  return 0;
 i = e_def_blanks(row, len, i + 1);
 if (len - i < (int) sizeof word - 1 || memcmp(row + i, word, sizeof word - 1) != 0)
  return 0;
 i = e_def_blanks(row, len, i + (int) sizeof word - 1);
 if (i >= len || (row[i] != '"' && row[i] != '<'))
  return 0;
 if (row[i] == '<')
 {
  end_mark = '>';
  *mode = E_DEF_MODE_SYSTEM;
 }
 else
 {
  end_mark = '"';
  *mode = E_DEF_MODE_QUOTED;
 }
 for (from = ++i; i < len && row[i] != end_mark; i++)
  ;
 if (i >= len || (size_t) (i - from) >= n || i == from)
  return 0;
 memcpy(out, row + from, (size_t) (i - from));
 out[i - from] = '\0';
 return 1;
}

/** The next #include of the rows from row @y on, outside a block comment.
    @inside is the comment state at row @y and is kept for the next call.
    Return the row of the line, or -1; @y is left on the row after it. */
static int e_def_next_include(E_DEF_ROWS *r, int *y, int *inside, char *out,
                              size_t n, int *mode)
{
 const unsigned char *row;
 int len;

 for (; *y < r->b->mxlines; (*y)++)
 {
  row = e_def_row(r, *y, &len);
  if (!row)
   break;
  if (!*inside && e_def_include_on(row, len, out, n, mode))
  {
   *inside = e_def_comment_after(row, len, *inside);
   return (*y)++;
  }
  *inside = e_def_comment_after(row, len, *inside);
 }
 return -1;
}

/** The index of the first symbol from @i on that is the asked @name, or
    @count when there is none. */
static size_t e_def_next_hit(const WpeSymbol *syms, size_t count, size_t i, const char *name)
{
 while (i < count && !e_def_name_is(&syms[i], name))
  i++;
 return i;
}

/** What one search carries from file to file. */
typedef struct {
 const char *name;           /* the asked name */
 char *file;                 /* receives the path of the file found in */
 int *num, *xn;              /* receive the row and the column after the name */
 int nold;                   /* the row of the last hit (Next Definition) */
 const char *oldfile;        /* and its file */
 struct dirfile **df;        /* the files already read */
 int *first;                 /* set once the last hit has been passed */
 int found;                  /* a definition was taken: @file names its file */
} E_DEF_SEARCH;

/* Did the search meet a file with more definitions than it lists, and which
   one?  The word "not found" would be a lie about the definitions it did not
   list, so e_show_nm_f says it when nothing was found (it clears this). */
static char e_def_cut_file[WPE_PATH_SIZE];
static int e_def_cut_seen;

static int e_find_def_in(E_DEF_SEARCH *sr, char *startfile, int mode,
                         const WpeSyntaxRule *inherited);

/**
 * e_def_take_hit - Decide what a definition of the asked name means.
 * @sr: the search; @path: the file it is in; @sym: the definition.
 *
 * A search for the first definition takes the first one it meets.  A search
 * for the next one passes the one it stopped at (same file, same row), and
 * takes the one after.  The row is the window's row, the one the cursor is
 * put on.
 * Return: 1 when this is the definition to show (the search is filled), else 0.
 */
static int e_def_take_hit(E_DEF_SEARCH *sr, const char *path, const WpeSymbol *sym)
{
 if (*sr->first)
 {
  e_find_def_found(sr->file, path);
  sr->found = 1;
  *sr->num = sym->line;
  *sr->xn = sym->col + (int) strlen(sym->name + sym->tail);
  return 1;
 }
 if (sym->line == sr->nold && sr->oldfile && !strcmp(path, sr->oldfile))
  *sr->first = 1;
 return 0;
}

/**
 * e_def_walk - Go through one file's definitions and includes in file order.
 * @sr: the search; @path: the file; @r: its rows; @syms/@count: its scan;
 * @rule: the rule the file was read with (given to its includes).
 *
 * A definition above an #include is met before the header's, one below it
 * after, as when the file is read from the top.
 * Return: 0 when the definition was found (the search is filled), else 1.
 */
static int e_def_walk(E_DEF_SEARCH *sr, const char *path, E_DEF_ROWS *r,
                      const WpeSymbol *syms, size_t count, const WpeSyntaxRule *rule)
{
 char inc[WPE_PATH_SIZE];
 int mode, y = 0, inside = 0;
 int inc_row = e_def_next_include(r, &y, &inside, inc, sizeof inc, &mode);
 size_t hit = e_def_next_hit(syms, count, 0, sr->name);

 while (inc_row >= 0 || hit < count)
 {
  if (inc_row >= 0 && (hit >= count || inc_row < syms[hit].line))
  {
   if (e_find_def_in(sr, inc, mode, rule) == 0)
    return 0;
   inc_row = e_def_next_include(r, &y, &inside, inc, sizeof inc, &mode);
  }
  else
  {
   if (e_def_take_hit(sr, path, &syms[hit]))
    return 0;
   hit = e_def_next_hit(syms, count, hit + 1, sr->name);
  }
 }
 return 1;
}

/** Can the search read @name as a source?  Only a file it may read (see
    e_aopen_stream) is opened as a window afterwards. */
static int e_def_readable(const char *name)
{
 FILE *fp = e_aopen_stream(name);

 if (!fp)
  return 0;
 fclose(fp);
 return 1;
}

/**
 * e_def_in_folders - Look for a file in each folder of the include path.
 * @name: the file as written; @path: the ':' list of include folders.
 *
 * The caller's @name is never written: a folder from an option file makes
 * "folder/name" as long as it likes, and the result belongs on the heap.  A
 * folder too long to try is said once, when the file was not found.
 * Return: the path the file was found at (the caller frees it), or NULL.
 */
static char *e_def_in_folders(const char *name, const char *path)
{
 char str[WPE_PATH_SIZE];
 char *found = NULL;
 int i, j, too_long = 0;
 size_t dlen;

 for (i = 0; path[i] && !found; i++)
 {
  for (j = i; path[i] && path[i] != ':'; i++)
   ;
  dlen = (size_t)(i - j);
  if (!path[i]) i--;     /* the last element: the loop's i++ ends it */
  if (e_aopen_in_folder(str, sizeof str, path + j, dlen, name) != 0)
  {
   too_long = 1;
   continue;
  }
  if (e_def_readable(str))
   found = wpe_path_dup(str);
 }
 if (!found && too_long)
  e_aopen_say_too_long();
 return found;
}

/** The open text window whose title is @name, or NULL. */
static FENSTER *e_def_window_titled(const char *name)
{
 ECNT *cn = WpeEditor;
 int i;

 for (i = 1; i <= cn->mxedt; i++)
 {
  if (e_window_is_text(cn->f[i]) && e_window_title_is(cn->f[i], name))
   return cn->f[i];
 }
 return NULL;
}

/** The open text window of the file at @path, or NULL; found without raising
    it, so a search that finds nothing leaves the desk as it was. */
static FENSTER *e_def_window_of_path(const char *path)
{
 ECNT *cn = WpeEditor;
 int i, whole = strchr(path, '/') != NULL;

 for (i = cn->mxedt; i > 0; i--)
 {
  if (e_window_is_text(cn->f[i]) && e_window_is_path(cn->f[i], path, whole))
   return cn->f[i];
 }
 return NULL;
}

/**
 * e_def_source - Find the window the search reads for a name, opening it.
 * @name: the file as written; @mode: how it may be found (E_DEF_BY_*);
 * @opened_at: receives the path found through the name or the include path
 * (a heap string the caller frees), or NULL for a window found by its title;
 * @fresh: receives 1 when this call opened the window.
 *
 * What the user gets: a file from disk is read as the editor reads it, in a
 * window, so the row a definition is on is the row the cursor goes to, even
 * when the editor broke a long line.  A window that is already open is read
 * as it is, with what was typed and not yet saved.
 * Return: the window, or NULL when the name is none of the three.
 */
static FENSTER *e_def_source(const char *name, int mode, char **opened_at, int *fresh)
{
 ECNT *cn = WpeEditor;
 FENSTER *w = NULL;
 char *at = NULL;
 int before = cn->mxedt;

 *opened_at = NULL;
 *fresh = 0;
 if (mode & E_DEF_BY_WINDOW)
  w = e_def_window_titled(name);
 if (w)
  return w;
 if ((mode & E_DEF_BY_NAME) && e_def_readable(name))
  at = wpe_path_dup(name);
 if (!at && (mode & E_DEF_BY_FOLDER))
  at = e_def_in_folders(name, e_prog.sys_include);
 if (!at)
  return NULL;
 w = e_def_window_of_path(at);
 if (!w && e_edit(cn, at) == 0)
 {
  w = cn->f[cn->mxedt];
  *fresh = cn->mxedt > before;
 }
 if (!w)
 {
  FREE(at);
  return NULL;
 }
 *opened_at = at;
 return w;
}

/**
 * e_def_rule - The language a window's definitions are read in.
 * @w: the window; @path: its path; @inherited: the rule of the file that
 * included it, or NULL.
 *
 * What the user gets: Show Definition finds what the palette's @ list shows
 * for the file, in any language the editor highlights.  A header with no
 * rule of its own (no extension) is read with the rule of the file that
 * included it, and a file with none of its own and no includer (a yacc file,
 * a README) is read as C, as it always was.
 */
static const WpeSyntaxRule *e_def_rule(FENSTER *w, const char *path,
                                       const WpeSyntaxRule *inherited)
{
 const WpeSyntaxRule *rule = w->c_st;

 if (!rule)
  rule = e_syntax_rule_for_file(path);
 if (!rule)
  rule = inherited;
 if (!rule)
  rule = e_syntax_rule_for_file(E_DEF_FALLBACK_NAME);
 return rule;
}

/** Remember that @path has more definitions than the search lists. */
static void e_def_note_cut(const char *path)
{
 if (e_def_cut_seen)
  return;
 e_def_cut_seen = 1;
 if (wpe_path_copy(e_def_cut_file, sizeof e_def_cut_file, path) != 0)
  e_def_cut_file[0] = '\0';
}

/**
 * e_def_scan_window - Read one window for the asked name.
 * @sr: the search; @w: the window; @path: its path; @inherited: the rule of
 * the file that included it, or NULL.
 * Return: 0 when found, else 1.
 */
static int e_def_scan_window(E_DEF_SEARCH *sr, FENSTER *w, const char *path,
                             const WpeSyntaxRule *inherited)
{
 E_DEF_ROWS rows = { NULL, NULL, 0 };
 const WpeSyntaxRule *rule = e_def_rule(w, path, inherited);
 WpeSymbol *syms;
 size_t count;
 int cut, ret;

 rows.b = e_window_text(w);
 if (!rule || !rows.b)
  return 1;
 count = e_def_list(rule, &rows, rows.b->mxlines, &syms, &cut);
 if (cut)
  e_def_note_cut(path);
 ret = e_def_walk(sr, path, &rows, syms, count, rule);
 if (syms)
 {
  wpe_symbols_free(syms, count);
  FREE(syms);
 }
 e_def_rows_free(&rows);
 return ret;
}

/**
 * e_def_release - Close a window the search opened and found nothing in.
 * @sr: the search; @w: the window; @path: its file; @fresh: whether the
 * search opened it.
 *
 * What the user gets: Show Definition through a project or a chain of headers
 * leaves open only the window of the definition, not one for every file it
 * read on the way.  The window of the file the definition was taken from
 * stays, and so does one the user already had open.
 */
static void e_def_release(const E_DEF_SEARCH *sr, FENSTER *w, const char *path,
                          int fresh)
{
 if (!fresh)
  return;
 if (sr->found && strcmp(sr->file, path) == 0)
  return;
 e_window_close(w);
}

/**
 * e_find_def - Look for the definition of @name in @startfile and what it
 * includes.
 * @startfile: the source to start in; @file: receives the path of the file
 * the definition is in, WPE_PATH_SIZE bytes.
 *
 * Opens the source (an include found through the include path is kept at its
 * real path, however long the folder), then scans it.  Used when the user
 * asks for a symbol's definition and it lives in a header.
 * Return: 0 found, 1 not found, -1 not opened, -2 already visited.
 */
static int e_find_def_in(E_DEF_SEARCH *sr, char *startfile, int mode,
                         const WpeSyntaxRule *inherited)
{
   FENSTER *w;
   char *opened_at = NULL;
   int i, ret, fresh;
   if(*sr->df)
   {  for(i = 0; i < (*sr->df)->anz; i++)
      if(!strcmp((*sr->df)->name[i], startfile)) return(-2);
   }
   *sr->df = e_c_add_df(startfile, *sr->df);
   w = e_def_source(startfile, mode, &opened_at, &fresh);
   if(!w) return(-1);
   ret = e_def_scan_window(sr, w, opened_at ? opened_at : startfile, inherited);
   e_def_release(sr, w, opened_at ? opened_at : startfile, fresh);
   FREE(opened_at);
   return(ret);
}

int e_find_def(name, startfile, mode, file, num, xn, nold, oldfile, df, first)
     char *name;
     char *startfile;
     int mode;
     char *file;
     int *num;
     int *xn;
     int nold;
     char *oldfile;
     struct dirfile **df;
     int *first;
{
   E_DEF_SEARCH sr;

   sr.name = name;
   sr.file = file;
   sr.num = num;
   sr.xn = xn;
   sr.nold = nold;
   sr.oldfile = oldfile;
   sr.df = df;
   sr.first = first;
   sr.found = 0;
   return(e_find_def_in(&sr, startfile, mode, NULL));
}

/**
 * e_say_file_path_too_long - Tell the user a project file's path was skipped.
 * @f: the window the box is shown over.
 *
 * Shown when a project's FILES holds a path the system cannot open and the
 * symbol was not found elsewhere, so a "not found" is not taken for "absent".
 */
static void e_say_file_path_too_long(FENSTER *f)
{
 char msg[WPE_PATH_MSG_MAX];

 wpe_path_say_too_long(msg, sizeof msg, "project file");
 e_error(msg, 0, f->fb);
}

/**
 * e_show_nm_project_unread - Show Definition could not read the project file.
 * @f: the window the box is shown over; @code: what e_read_var returned;
 * @why: the refusal e_read_var filled.
 * Return: -1, the answer of a definition that was not shown.
 *
 * What the user gets: a project closed to reading says so ("Cannot open
 * project file ...: Permission denied.") instead of "<symbol> not found!",
 * which sent them looking for a typo.  A read that ran out of memory has
 * already said so.
 */
static int e_show_nm_project_unread(FENSTER *f, int code, const WpeReadOutcome *why)
{
 if (code == E_PRJ_READ_NOT_OPENED)
  e_prj_say_not_opened(f, e_prog.project, why);
 WpeMouseRestoreShape();
 return(-1);
}

/**
 * e_show_nm_not_found - Say the asked name has no definition.
 * @f: the window the box is shown over; @name: the asked name.
 *
 * What the user gets: "<name> not found!", or, when a file had more
 * definitions than the search lists, that the list stopped, so the word is
 * not taken for "the name is not there".
 */
static void e_show_nm_not_found(FENSTER *f, const char *name)
{
 char msg[WPE_PATH_MSG_MAX];

 if (e_def_cut_seen)
  (void)WPE_FMT_SHOWN(msg, "%s not found in the first %d definitions of %s!",
                      name, E_DEF_SYMBOLS_MAX, e_def_cut_file);
 else
  (void)WPE_FMT_SHOWN(msg, "%s not found!", name);
 e_error(msg, 0, f->fb);
}

/**
 * e_show_nm_land - Put the cursor right after the definition that was found.
 * @f: the window of the file; @num: the row of the definition; @end: the byte
 * after the name on that row; @name: the name that was asked.
 *
 * What the user gets: the cursor is on the row of the definition, just after
 * the name, and the name is marked as a find.  The row and the byte come from
 * the scan of this window's text, so they are where the name is whatever the
 * width of the lines in the file.
 */
static void e_show_nm_land(FENSTER *f, int num, int end, const char *name)
{
 int len = (int) strlen(name);
 int start = end - len;

 if (start < 0)
  start = 0;
 e_buffer_find_set(e_window_text(f), num, start, start + len);
 e_buffer_cursor_from(e_window_text(f), E_BUFFER_MARK_FIND_E);
 e_cursor(f, 1);
 e_buffer_find_mark_restore(e_window_text(f), num);
 e_schirm(f, 1);
}

int e_show_nm_f(char *name, FENSTER *f, int oldn, char **oldname)
{
 int i, j, ret, num, x, first = oldn < 0 ? 1 : 0, skipped = 0;
 char str[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 struct dirfile *df, *fdf = NULL;
 WpeReadOutcome why;

 e_aopen_said_too_long = 0;      /* one search, one word about a long include folder */
 e_def_cut_seen = 0;             /* and about a file the list was cut for */
#ifndef TESTSDEF
 if (!access(e_prog.project, 0))
 {
  WpeMouseChangeShape(WpeWorkingShape);
  ret = e_read_var(f, &why);
  if (ret != 0)
   return(e_show_nm_project_unread(f, ret, &why));
  df = e_p_get_var("FILES");
  if (!df)
  {
   e_error(e_p_msg[ERR_NOTHING], 0, f->fb);
   WpeMouseRestoreShape();
   return(-1);
  }
  for (i = 0, ret = 1; i < df->anz && ret; i++)
  {
   /* A FILES entry the system could not open is skipped, and said once. */
   if (wpe_path_copy(str, sizeof str, df->name[i]) != 0)
   {
    skipped = 1;
    continue;
   }
   ret = e_find_def(name, str, E_DEF_MODE_QUOTED, file, &num, &x, oldn,
     *oldname, &fdf, &first);
  }
  freedf(df);
  if (skipped && ret)
   e_say_file_path_too_long(f);
 }
 else
#endif
 {
  if (!DTMD_ISTEXT(f->dtmd)) return(-1);
  WpeMouseChangeShape(WpeWorkingShape);
  if (wpe_path_copy(str, sizeof str, f->datnam) != 0)
   str[0] = '\0';
  ret = e_find_def(name, str, E_DEF_MODE_QUOTED, file, &num, &x, oldn,
    *oldname, &fdf, &first);
 }
 freedf(fdf);
 if (ret)
 {
  e_show_nm_not_found(f, name);
  WpeMouseRestoreShape();
  return(-1);
 }
 if (*oldname) FREE(*oldname);
 *oldname = wpe_path_dup(file);
 if (!*oldname)
 {
  WpeMouseRestoreShape();
  return(-1);
 }
 for (i = strlen(file)-1; i >= 0 && file[i] != '/'; i--)
  ;
 for (j = f->ed->mxedt; j > 0; j--)
 {
  if (e_window_is_path(f->ed->f[j], file, i >= 0)) break;
 }
 if (j > 0) e_switch_window(f->ed->edt[j], f->ed->f[f->ed->mxedt]);
 else if (e_edit(f->ed, file) != 0)
 {
  WpeMouseRestoreShape();          /* the definition's file did not open */
  return(-1);
 }
 e_show_nm_land(f->ed->f[f->ed->mxedt], num, x, name);
 WpeMouseRestoreShape();
 return(num);
}

struct {
 int num;
 char *str, *file;
}  sh_df = {  -1, NULL  };

int e_sh_def(FENSTER *f)
{
 char str[E_ARG_FIELD_MAX + 1];

 if (f->ed->shdf && f->ed->shdf->anz > 0)
  snprintf(str, sizeof str, "%s", f->ed->shdf->name[0]);
 else
  str[0] = '\0';
 if (e_add_arguments(str, sizeof str, "Show Definition", f, 0 , AltB, &f->ed->shdf))
 {
  if (sh_df.str)
   FREE(sh_df.str);
  sh_df.str = MALLOC((strlen(str)+1)*sizeof(char));
  strcpy(sh_df.str, str);
  if (sh_df.file)
  {
   FREE(sh_df.file);
   sh_df.file = NULL;
  }
  f->ed->shdf = e_add_df(str, f->ed->shdf);
  sh_df.num = e_show_nm_f(str, f, -1, &sh_df.file);
 }
 return(0);
}

int e_sh_nxt_def(FENSTER *f)
{
 if (sh_df.num >= 0 && sh_df.str && sh_df.file)
 {
  sh_df.num = e_show_nm_f(sh_df.str, f, sh_df.num, &sh_df.file);
 }
 return(0);
}

/**
 * e_nxt_brk - Jump to the bracket that goes with the one under the cursor.
 * @f: the window
 *
 * Behind Run > Matching BracKet: the cursor lands on the partner of the
 * brace, parenthesis or bracket it stands on (or on the enclosing opener when
 * it stands on anything else).  When there is none a message says so and the
 * cursor stays where it is.  The search is e_brk_match() in we_brkmatch.c.
 */
int e_nxt_brk(FENSTER *f)
{
 int y, x;

 if (e_brk_match(e_window_text(f), &y, &x) == 0)
 {
  e_buffer_cursor_set(e_window_text(f), y, x);
  return(0);
 }
 return(e_error("No Matching Bracket!", 0, f->ed->fb));
}

char *e_mbt_mk_sp(char *str, int n, int sw, int *m)
{
 int k;

 if (!sw) *m = n;
 else *m = n / sw + n % sw;
 str = REALLOC(str, (*m+1)*sizeof(char));
 if (!sw) k = 0;
 else for (k = 0; k < n / sw; k++) str[k] = '\t';
 for (; k < *m; k++) str[k] = ' ';
 str[*m] = '\0';
 return(str);
}

int e_mbt_str(BUFFER *b, int *ii, int *jj, unsigned char c, int n, int sw,
  int *cmnd)
{
 int i = *ii, j = *jj + 1, bsp;

 if (*cmnd != 2)
  *cmnd = 0;
 for (bsp = 0; j < wpe_row_len(b, i) && (wpe_row_byte(b, i, j) != c || bsp); j++)
 {
  if (wpe_row_byte(b, i, j) == '\\')
   bsp = !bsp;
  else
   bsp = 0;
  if (j == wpe_row_len(b, i) - 1 && bsp && i < b->mxlines-1)
  {
   char *str = MALLOC(1);
   int m;

   i++;
   bsp = 0;
   for (j = 0, m = wpe_row_len(b, i); j < m && isspace(wpe_row_byte(b, i, j)); j++)
    ;
   if (j > 0)
    e_del_nchar(b, e_window_screen(b->f), 0, i, j);
   if (j < m)
   {
    str = e_mbt_mk_sp(str, n+b->cn->autoindent, sw, &m);
    e_ins_nchar(b, e_window_screen(b->f), str, 0, i, m);
   }
   j = -1;
   FREE(str);
  }
 }
 *ii = i;
 *jj = j;
 return(0);  
}

int e_mbt_cnd(BUFFER *b, int *ii, int *jj, int n, int sw, int *cmnd)
{
 int i = *ii, j = *jj + 2;

 for (; wpe_row_byte(b, i, j) != '*' || wpe_row_byte(b, i, j + 1) != '/'; j++)
 {
  if (j >= wpe_row_len(b, i) - 1)
  {
   if (i < b->mxlines-1)
   {
    char *str = MALLOC(1);
    int m;

    i++;
    for (j = 0, m = wpe_row_len(b, i); j < m && isspace(wpe_row_byte(b, i, j)); j++)
     ;
    if (j > 0)
     e_del_nchar(b, e_window_screen(b->f), 0, i, j);
    if (j < m && (wpe_row_byte(b, i, 0) != '*' || wpe_row_byte(b, i, 1) != '/'))
    {
     str = e_mbt_mk_sp(str, n+b->cn->autoindent, sw, &m);
     e_ins_nchar(b, e_window_screen(b->f), str, 0, i, m);
    }
    j = -1;
    FREE(str);
    if (*cmnd == 2)
     *cmnd = 1;
   }
   else
    break;
  }
 }
 *ii = i;
 *jj = j+1;
 return(0);  
}

int e_mk_beauty(int sw, int ndif, FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;
 int bg, nd, m, n, i, j, k, brk, cbrk = 0, nif = 0, nic = 0;
 int nstrct = 0, cmnd, cm_sv;
 char *tstr;
 char *bstr;
 int *nvek;
 int *ifvekb;
 int *ifvekr;
 int *vkcs;
 int *vkcb;
 POINT sa, se, sb;

 /* Beautify asks before reserving memory, so a closed window only says why. */
 f = e_edit_window(f, "Beautify block");
 if (f == NULL)
  return(0);
 tstr = MALLOC(sizeof(char));
 bstr = MALLOC((ndif+1)*sizeof(char));
 nvek = MALLOC(sizeof(int));
 ifvekb = MALLOC(sizeof(int));
 ifvekr = MALLOC(sizeof(int));
 vkcs = MALLOC(sizeof(int));
 vkcb = MALLOC(sizeof(int));
 *ifvekb = 0;
 *ifvekr = 0;
 *vkcs = 0;
 *vkcb = 0;
 WpeMouseChangeShape(WpeWorkingShape);
 b = e_window_text(f);
 s = e_window_screen(f);
 sa = s->mark_begin;  se = s->mark_end;  sb = b->b;
 if (sw & 1)
 {
  if (sw & 2)  bg = i = b->b.x == 0 ? b->b.y : b->b.y + 1;
  else  bg = i = s->mark_begin.x == 0 ? s->mark_begin.y : s->mark_begin.y + 1;
  nd = s->mark_end.x == 0 ? s->mark_end.y : s->mark_end.y + 1;
  if (nd > b->mxlines) nd = b->mxlines;
 }
 else
 {
  if (sw & 2)  bg = i = b->b.x == 0 ? b->b.y : b->b.y + 1;
  else  bg = i = 0;
  nd = b->mxlines;
 }
 if (s->mark_begin.y < 0 || (s->mark_begin.y == 0 && s->mark_begin.x <= 0))
  n = 0;
 else
 {
  for (n = j = 0; j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++)
  {
   if (wpe_row_byte(b, i, j) == ' ') n++;
   else if (wpe_row_byte(b, i, j) == '\t')
    n += f->ed->tabn - (n % f->ed->tabn);
  }
 }
 tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
 for (k = 0; k < ndif; k++)
  bstr[k] = ' ';
 bstr[ndif] = '\0';
 nvek[0] = n;
 for (cm_sv = 1, cmnd = 1, brk = 0; i < nd; i++)
 {
  for (j = 0; j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++)
   ;
  if (i > bg)
  {
   for (k = wpe_row_len(b, i-1)-1; k >= 0 && isspace(wpe_row_byte(b, i-1, k)); k--);
   if (k >= 0) e_del_nchar(b, s, k + 1, i-1, wpe_row_len(b, i-1)-1-k);
   e_del_nchar(b, s, 0, i, j);
   if (wpe_row_len(b, i) > 0 && wpe_row_byte(b, i, 0) != '#' &&
     (wpe_row_byte(b, i, 0) != '/' || wpe_row_byte(b, i, 1) != '*'))
   {
    if ((cmnd == 0 && (!cm_sv || wpe_row_byte(b, i, 0) != '{')) ||
      (cmnd == 2 && wpe_row_byte(b, i-1, k) == '\\'))
    {
     tstr = e_mbt_mk_sp(tstr, !cmnd ? n+b->cn->autoindent : b->cn->autoindent,
       (sw & 4) ? 0 : f->ed->tabn, &m);
     e_ins_nchar(b, s, tstr, 0, i, m);
     j = m;
     tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
    }
    else
    {
     e_ins_nchar(b, s, tstr, 0, i, m);
     j = m;
     if (cmnd == 0) cmnd = 1;
    }
   }
  }
  if (cmnd == 0) cm_sv = cbrk ? 1 : 0;
  else cm_sv = cmnd;
  for (cmnd = 1; j < wpe_row_len(b, i); j++)
  {
   if (wpe_row_byte(b, i, j) == '\"')
    e_mbt_str(b, &i, &j, '\"', n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
   else if (wpe_row_byte(b, i, j) == '\'')
    e_mbt_str(b, &i, &j, '\'', n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
   else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '*')
    e_mbt_cnd(b, &i, &j, n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
   else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '/') break;
   else if (wpe_row_byte(b, i, j) == ';') {  cmnd = cbrk ? 0 : 1;  nstrct = 0;  }
   else if (wpe_row_byte(b, i, j) == '#' && ispif(wpe_row_text(b, i, 0)))
   {
    nif++;
    ifvekb = REALLOC(ifvekb, (nif+1)*sizeof(int));
    ifvekr = REALLOC(ifvekr, (nif+1)*sizeof(int));
    ifvekb[nif] = brk;
    ifvekr[nif] = cbrk;
    cmnd = 2;
   }
   else if (wpe_row_byte(b, i, j) == '#' && nif > 0 && ispelse(wpe_row_text(b, i, 0)))
   {
    brk = ifvekb[nif];
    cbrk = ifvekr[nif];
    n = nvek[brk];
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
    cmnd = 2;
   }
   else if (wpe_row_byte(b, i, j) == '#' && ispendif(wpe_row_text(b, i, 0)))
   {  nif--;  cmnd = 2;  }
   else if (wpe_row_byte(b, i, j) == '#')
   {
    cmnd = 2;
    for (j++; j < wpe_row_len(b, i); j++)
    {
     if (j == wpe_row_len(b, i) - 1 && i < b->mxlines-1 && wpe_row_byte(b, i, j) == '\\')
     {  i++;  j = 0;  }
     else if (wpe_row_byte(b, i, j) == '\"')
      e_mbt_str(b, &i, &j, '\"', n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
     else if (wpe_row_byte(b, i, j) == '\'')
      e_mbt_str(b, &i, &j, '\'', n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
     else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '*')
      e_mbt_cnd(b, &i, &j, n, (sw & 4) ? 0 : f->ed->tabn, &cmnd);
     else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '/') break;
    }
    if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '/') break;
   }
   else if (wpe_row_byte(b, i, j) == '(') {  nstrct = 0;  cmnd = 0;  cbrk++;  }
   else if (wpe_row_byte(b, i, j) == ')') {  nstrct = 0;  cmnd = 0;  cbrk--;  }
   else if (wpe_row_byte(b, i, j) == '{')
   {
    brk++;
    cmnd = 1;
    for (k = j + 1; k < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, k)); k++);
    if (k < wpe_row_len(b, i) && (wpe_row_byte(b, i, k) != '/' ||
      (wpe_row_byte(b, i, k + 1) != '*' && wpe_row_byte(b, i, k + 1) != '/')))
    {
     e_del_nchar(b, s, j+1, i, k-j-1);
     e_ins_nchar(b, s, bstr, j+1, i, ndif-1);
    }
    if (nstrct == 1)
    {
     if (k >= wpe_row_len(b, i)) n = nvek[brk-1];
     else
     {
      for (k = j - 1; k >= 0 && isspace(wpe_row_byte(b, i, k)); k--);
      if (k >= 0) nstrct++;
     }
     nstrct++;
     nic++;
     vkcb = REALLOC(vkcb, (nic+1)*sizeof(int));
     vkcs = REALLOC(vkcs, (nic+1)*sizeof(int));
     vkcs[nic] = 0;
     vkcb[nic] = brk-1;
    }
    else
    {
     for(n = k = 0; k < j; k++)
     {
      if (wpe_row_byte(b, i, k) == '\t')
       n += f->ed->tabn - (n % f->ed->tabn);
      else n++;
     }
    }
    n += ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
    nvek = REALLOC(nvek, (brk+1)*sizeof(int));
    nvek[brk] = n;
   }
   else if (wpe_row_byte(b, i, j) == '}')
   {
    brk--;
    cmnd = 1;
    nstrct = 0;
    if (nic > 0 && vkcb[nic] == brk - 1)
    {  n = nvek[brk];  nic--;  brk--;  }
    if (brk < 0)
    {
     FREE(tstr);  FREE(bstr);  FREE(nvek);
     FREE(ifvekb);  FREE(ifvekr);
     FREE(vkcs);  FREE(vkcb);
     e_buffer_block_set(b, &sa, &se);  e_buffer_cursor_set(b, sb.y, sb.x);
     e_schirm(f, 1);
     WpeMouseRestoreShape();
     return(0);
    }
    n -= ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
    for (k = j - 1; k >= 0 && isspace(wpe_row_byte(b, i, k)); k--);
    e_del_nchar(b, s, k+1, i, j-1-k);
    if (k > 0)
    {  e_ins_nchar(b, s, bstr, k+1, i, ndif-1);  j = k+ndif+1;  }
    else
    {  e_ins_nchar(b, s, tstr, k+1, i, m);  j = k+m+2;  }
    n = nvek[brk];
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
   }
   else if (((j == 0 || !isalnum1(wpe_row_byte(b, i, j-1))) &&
     (iscase(wpe_row_text(b, i, j)) || isstatus(wpe_row_text(b, i, j)))) ||
     (nstrct > 1 && isalnum1(wpe_row_byte(b, i, j))))
   {
    if (vkcs[nic])
    {
     n = nvek[vkcb[nic]+1];
     tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
     for (k = j - 1; k >= 0 && isspace(wpe_row_byte(b, i, k)); k--);
     e_del_nchar(b, s, k+1, i, j-1-k);
     if (k > 0)
     {  e_ins_nchar(b, s, bstr, k+1, i, ndif-1);  j = k+ndif+1;  }
     else
     {  e_ins_nchar(b, s, tstr, k+1, i, m);  j = k+m+2;  }
    }
    else
    {  brk++;  vkcs[nic] = 1;  }
    if (nstrct < 2 || isstatus(wpe_row_text(b, i, j)))
    {
     for (j++; j < wpe_row_len(b, i) && wpe_row_byte(b, i, j) != ':'; j++);
     for (k = j + 1; k < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, k)); k++);
     if (k < wpe_row_len(b, i) && (wpe_row_byte(b, i, k) != '/' ||
       (wpe_row_byte(b, i, k + 1) != '*' && wpe_row_byte(b, i, k + 1) != '/')))
     {
      e_del_nchar(b, s, j+1, i, k-j-1);
      e_ins_nchar(b, s, bstr, j+1, i, ndif-1);
      for (n = k = 0; k < j; k++)
      {
       if (wpe_row_byte(b, i, k) == '\t')
        n += f->ed->tabn - (n % f->ed->tabn);
       else
        n++;
      }
     }
    }
    else if (nstrct == 2)
     e_ins_nchar(b, s, bstr, j, i, ndif);
    else
     j--;
    n += ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : f->ed->tabn, &m);
    nvek = REALLOC(nvek, (brk+1)*sizeof(int));
    nvek[brk] = n;
    cmnd = 3;
    nstrct = 0;
   }
   else if ((j == 0 || !isalnum1(wpe_row_byte(b, i, j-1))) &&
     (!strncmp(wpe_row_text(b, i, j), "switch", 6) && !isalnum1(wpe_row_byte(b, i, j + 6))))
   {
    nic++;
    vkcb = REALLOC(vkcb, (nic+1)*sizeof(int));
    vkcs = REALLOC(vkcs, (nic+1)*sizeof(int));
    vkcs[nic] = 0;
    vkcb[nic] = brk;
   }
   else if ((j == 0 || !isalnum1(wpe_row_byte(b, i, j-1))) &&
     ((!strncmp(wpe_row_text(b, i, j), "class", 5) && !isalnum1(wpe_row_byte(b, i, j + 5))) ||
     (!strncmp(wpe_row_text(b, i, j), "struct", 6) && !isalnum1(wpe_row_byte(b, i, j + 6)))))
    nstrct = 1;
   else if (cmnd == 1 && !isspace(wpe_row_byte(b, i, j)))
    cmnd = 0;
   else if (cmnd == 3 && wpe_row_byte(b, i, j) == ':') cmnd = 1;
  }
 }
 FREE(nvek);  FREE(tstr);  FREE(bstr);
 FREE(ifvekb);  FREE(ifvekr);
 FREE(vkcs);  FREE(vkcb);
 e_buffer_block_set(b, &sa, &se);
 e_buffer_cursor_set(b, sb.y, sb.x);
 e_schirm(f, 1);
 WpeMouseRestoreShape();
 return(0);
}

int e_p_beautify(FENSTER *f)
{
 static int b_sw = 0;
 int ret;
 W_OPTSTR *o;

 f = e_edit_window(f, "Beautify");
 if (f == NULL)
  return(0);
 o = e_init_opt_kst(f);
 if (!o) return(-1);
 o->xa = 21;  o->ya = 3;  o->xe = 52;  o->ye = 19;
 o->bgsw = AltO;
 o->name = "Beautify";
 o->crsw = AltO;
 e_add_txtstr(4, 2, "Begin:", o);
 e_add_txtstr(4, 6, "Scope:", o);
 e_add_numstr(4, 12, 26, 12, WPE_NUM(WPE_NUM_AUTOINDENT), 0, AltN, "Number of Columns:", f->ed->autoindent, o);
 e_add_sswstr(5, 10, 3, AltT, (b_sw & 4) ? 1 : 0, "No Tabulators     ", o);
 e_add_pswstr(0, 5, 3, 0, AltG, 0, "Global            ", o);
 e_add_pswstr(0, 5, 4, 0, AltS, b_sw & 1, "Selected Text     ", o);
 e_add_pswstr(1, 5, 7, 0, AltE, 0, "Entire Scope      ", o);
 e_add_pswstr(1, 5, 8, 0, AltF, (b_sw & 2) ? 1 : 0, "From Cursor       ", o);
 e_add_bttstr(7, 14, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(18, 14, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC)
 {
  b_sw = o->pstr[0]->num + (o->pstr[1]->num << 1) + (o->sstr[0]->num << 2);
  if (e_number_store(f->ed, WPE_NUM(WPE_NUM_AUTOINDENT), o->nstr[0]->num) != 0)
   e_error("A number is outside its range", 0, f->fb);
  e_mk_beauty(b_sw, f->ed->autoindent, f);
 }
 freeostr(o);
 return(0);
}

#endif

