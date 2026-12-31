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
#include "we_cancel.h"
#include "we_rowread.h"
#include "we_synrow.h"
#include "we_symbols.h"
#include "we_symwin.h"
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
 * e_syntax_class_colour - The colour a class of text has in a window.
 * @s: the window's screen, whose colour set is read; @class: what the walk
 * says a byte is.
 *
 * The one place a class turns into a colour, so the painter never decides
 * what a byte is and the walk never knows a colour.
 */
static int e_syntax_class_colour(const SCHIRM *s, WpeSynClass class)
{
 if (class == WPE_SYN_KEYWORD)
  return FRB1;
 if (class == WPE_SYN_CONSTANT)
  return FRB2;
 if (class == WPE_SYN_DIRECTIVE)
  return FRB3;
 if (class == WPE_SYN_COMMENT)
  return FRB4;
 return FRB5;
}

/**
 * e_syntax_colour_at - The colour of byte @i of a row, stepping the walk over
 * every byte up to it.
 * @s: the window's screen; @walk: the walk of the row; @i: the byte index,
 * never lower than the one asked before; @len: the row's length.
 *
 * The painter does not draw every byte (the bytes left of the view and the
 * later bytes of a multi-byte character are skipped), but the walk must see
 * them all, so the colour of a byte never depends on what is on the screen.
 * An @i at the row's end gives the colour of the blank cells after the text.
 */
static int e_syntax_colour_at(const SCHIRM *s, WpeSynWalk *walk, int i, int len)
{
 WpeSynClass class;

 while (walk->at < i && walk->at < len)
  wpe_syn_walk_step(walk);
 class = wpe_syn_walk_step(walk);
 return e_syntax_class_colour(s, class);
}

/**
 * e_syntax_state_after - The state the row after row @y starts in, when row
 * @y starts in @state.
 * @b: the text of a window whose file has syntax colours (b->f->c_st);
 * @y: a row; @state: the state row @y starts in.
 *
 * The one step that turns the state a row starts in into the state the next
 * row starts in, whatever asks: the colours of a whole text, the rows an edit
 * touched, a file the tools rewrote.  The next row starts afresh when its
 * language marks a continued row by a column and the next row has a blank
 * there; otherwise it takes what row @y leaves open.
 * Return: the state for row @y + 1.
 */
int e_syntax_state_after(const BUFFER *b, int y, int state)
{
 const WpeSyntaxRule *rule = b->f->c_st;

 if (!wpe_syn_row_continues(rule, wpe_row_bytes(b, y + 1, NULL),
       wpe_row_len(b, y + 1), wpe_row_ends_line(b, y + 1)))
  return WPE_SYN_START;
 return wpe_syn_row_end(rule, wpe_row_bytes(b, y, NULL), wpe_row_len(b, y),
   state);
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
 * e_sc_nw_txt - Recompute the colours of the rows below an edit.
 * @y: the first row the edit touched; @b: the text of a window whose file has
 * syntax colours; @sw: unused, the rows' states move with the rows now.
 *
 * After an edit that opens or closes a comment or a string, the rows below
 * are painted from the new state, not the old one.  It is the buffer owner's
 * incremental step, so a tool that rewrote the file and a key typed in the
 * window recompute alike.
 */
int e_sc_nw_txt(int y, BUFFER *b, int sw)
{
 (void) sw;
 wpe_buffer_syntax_changed(b, y);
 return(0);
}

/**
 * e_sc_txt - The state every row of a text starts in.
 * @c_sw: the array to fill, or NULL to make one; @b: the text of a window
 * whose file has syntax colours.
 *
 * Used when a file is opened or the colours are switched on, so every row is
 * painted as the same text would be painted after any edit.
 * Return: the array, one state per row.
 */
int *e_sc_txt(int *c_sw, BUFFER *b)
{
 int i;

 wpe_buffer_trace("syntax walk from=0 rows=%d", b->mxlines);
 if (!c_sw)
  c_sw = MALLOC(b->mx.y * sizeof(int));
 c_sw[0] = WPE_SYN_START;
 for (i = 0; i < b->mxlines-1; i++)
  c_sw[i+1] = e_syntax_state_after(b, i, c_sw[i]);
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
 extern const char *e_lsp_inlay_eol_text(const BUFFER *b, int y);
 extern int e_lsp_inlay_color(SCHIRM *s, int base);
 SCHIRM *s = e_window_screen(f);
 const char *hint;
 int j = *jp, limit = NUM_COLS_ON_SCREEN + s->c.x - 1, attr;
 int sx = f->a.x - s->c.x + 1, sy = y - s->c.y + f->a.y + 1;

 if (!e_lsp_inlay_active_for(f))
  return;
 hint = e_lsp_inlay_eol_text(e_window_text(f), y);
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
 /* The cells of the unit at the window's left edge that the edge hides: the
    walk starts at that unit and paints those cells as blanks. */
 int cut = 0;
 int hidden, painted;
 WpeRowUnit u;
 WpeSynWalk walk;
#ifdef DEBUGGER
 int fsw = 0;
 int hollow = 0;   /* the breakpoint on this line is not confirmed yet */
 int emark = 0;    /* the colour of the mark of this line when it is empty */
 int j0 = 0;       /* the cell where an empty line's mark goes */
 int endmark = 0;  /* the end-of-line sign is drawn in that cell */
 /* Inline LSP decorations: recolor cells inside a problem's range (errors red,
    warnings amber) or a document-highlight span (found-word colour).  The
    per-line gate keeps the per-character query (e_lsp_decor_attr_at) free of any
    path work; both are no-ops unless a language server is attached to f. */
 extern int e_lsp_decor_active_for(FENSTER *f);
 extern int e_lsp_decor_attr_at(const BUFFER *b, SCHIRM *s, int y, int x, int base);
 int diag_on = e_lsp_decor_active_for(f);
#endif

 i = wpe_row_edge(b, y, s->c.x, f->ed->tabn, &cut);
 wpe_syn_walk_begin(&walk, f->c_st, wpe_row_bytes(b, y, NULL),
   wpe_row_len(b, y), f->c_sw[y]);
 for (k = 0; k < i; k++)
  wpe_syn_walk_step(&walk);
#ifdef DEBUGGER
 for (j = 1; j <= s->brp[0]; j++)
  if (s->brp[j] == y)
  {
   fsw = 1;
   break;
  }
 if (fsw)
  hollow = e_d_brk_drawn_hollow(f, y + 1);
 for (j = s->c.x; i < wpe_row_len(b, y) && j < NUM_COLS_ON_SCREEN + s->c.x - 1; i++, j++)
 {
  frb = e_syntax_colour_at(s, &walk, i, wpe_row_len(b, y));
  if ( y == s->da.y && i >= s->da.x && i < s->de.x )
   frb = s->fb->dy.fb;
  else if (fsw && hollow)
   frb = s->fb->du.fb;
  else if (fsw)
   frb = s->fb->db.fb;
  else if (e_buffer_find_covers(s, y, i))
   frb = s->fb->ek.fb;
#else
 for (j = s->c.x; i < wpe_row_len(b, y) && j < NUM_COLS_ON_SCREEN + s->c.x - 1; i++, j++)
 {
  frb = e_syntax_colour_at(s, &walk, i, wpe_row_len(b, y));
  if (e_buffer_find_covers(s, y, i))
   frb = s->fb->ek.fb;
#endif
  else if ((y < s->mark_end.y && ( y > s->mark_begin.y ||
           (y == s->mark_begin.y && i >= s->mark_begin.x))) ||
           (y == s->mark_end.y && i < s->mark_end.x && ( y > s->mark_begin.y ||
           (y == s->mark_begin.y && i >= s->mark_begin.x))))
   frb = s->fb->ez.fb;
#ifdef DEBUGGER
  if (diag_on)
   frb = e_lsp_decor_attr_at(b, s, y, i, frb);  /* recolor LSP problem/highlight cells */
#endif
  /* Only the unit at the window's left edge can be cut by it, so the count
     is taken once and the walk goes on from its own cells. */
  hidden = cut;
  cut = 0;
  wpe_row_unit_at(b, y, i, j - hidden, f->ed->tabn, &u);
  painted = e_pr_row_unit(f, y, j, &u, hidden, frb);
  if (painted == E_PR_ROW_ENDS)
   return;
  i += u.bytes - 1;   /* the loop's own step takes the unit's first byte */
  j += painted - 1;   /* and its first cell */
 }

 frb = e_syntax_colour_at(s, &walk, i, wpe_row_len(b, y));

#ifdef DEBUGGER
 emark = e_empty_row_mark(s, y, fsw, hollow, wpe_row_len(b, y));
 j0 = j;
#endif
 if ((i == wpe_row_len(b, y)) && (f->ed->edopt & ED_SHOW_ENDMARKS) &&
   (DTMD_ISMARKABLE(f->dtmd)) && (j < NUM_COLS_ON_SCREEN + s->c.x - 1) &&
   !wpe_row_ends_before_edge(b, y, s->c.x, f->ed->tabn))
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
 endmark = j > j0;
 if (i == wpe_row_len(b, y))       /* whole line fit -> room for EOL inlay hints */
  e_pr_inlay_eol(f, y, &j, frb);
#endif
 for (; j < NUM_COLS_ON_SCREEN + s->c.x - 1; j++)
  e_pr_char(f->a.x - s->c.x + j + 1, y - s->c.y + f->a.y + 1, ' ', frb);
#ifdef DEBUGGER
 if (emark && j0 < NUM_COLS_ON_SCREEN + s->c.x - 1)
  e_pr_empty_row_cell(f->a.x - s->c.x + j0 + 1, y - s->c.y + f->a.y + 1, emark, endmark,
    wpe_row_ends_line(b, y));
#endif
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
 return(wpe_path_fits(strlen(out), n) ? 0 : -1);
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

/** The file name whose extension names the rule a file with no rule of its
    own is read with: the editor's own language, as the old search read all.
    The palette's @ list reads a file with no rule as "nothing to list"; Show
    Definition has always read a README or a yacc file as C, and keeps doing
    so.  It also lands after the name and marks it as a find (e_show_nm_land),
    where the palette's jump lands on the start of the whole name. */
#define E_DEF_FALLBACK_NAME "x.c"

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

/**
 * e_def_row_start - What a row of the searched file starts inside of.
 * @rule: the language the file is read with; @row/@len: the row; @carried:
 * the state the row above handed on.
 *
 * What the user gets: an #include below a comment or a string is found, or
 * left alone, exactly where the colours show it to be code, whatever the
 * language spells a comment with (a block comment opener inside a line
 * comment or a string opens nothing).  It is the highlighter's own walk, not
 * a second reading.
 * Return: the state the row starts in (WPE_SYN_START for code).
 */
static WpeSynState e_def_row_start(const WpeSyntaxRule *rule, const unsigned char *row,
                                   int len, WpeSynState carried)
{
 if (!wpe_syn_row_continues(rule, row, len, 1))
  return WPE_SYN_START;
 return carried;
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

/** The next #include of the rows from row @y on that starts in code, as the
    highlighter of @rule reads the file.  @state is what the row @y starts
    inside of (the walk's state) and is kept for the next call.
    Return the row of the line, or -1; @y is left on the row after it. */
static int e_def_next_include(const WpeSyntaxRule *rule, WpeSymRows *r, int *y,
                              WpeSynState *state, char *out, size_t n, int *mode)
{
 const unsigned char *row;
 WpeSynState start;
 int len;

 for (; *y < r->b->mxlines; (*y)++)
 {
  row = wpe_symbols_row(r, *y, &len);
  if (!row)
   break;
  start = e_def_row_start(rule, row, len, *state);
  *state = wpe_syn_row_end(rule, row, len, start);
  if (start == WPE_SYN_START && e_def_include_on(row, len, out, n, mode))
   return (*y)++;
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
static int e_def_walk(E_DEF_SEARCH *sr, const char *path, WpeSymRows *r,
                      const WpeSymbol *syms, size_t count, const WpeSyntaxRule *rule)
{
 char inc[WPE_PATH_SIZE];
 int mode, y = 0;
 WpeSynState state = WPE_SYN_START;
 int inc_row = e_def_next_include(rule, r, &y, &state, inc, sizeof inc, &mode);
 size_t hit = e_def_next_hit(syms, count, 0, sr->name);

 while (inc_row >= 0 || hit < count)
 {
  if (inc_row >= 0 && (hit >= count || inc_row < syms[hit].line))
  {
   if (e_find_def_in(sr, inc, mode, rule) == 0)
    return 0;
   inc_row = e_def_next_include(rule, r, &y, &state, inc, sizeof inc, &mode);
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

/** What the search reads one file from: the rows, and what to give back. */
typedef struct {
 const BUFFER *text;            /* the rows to scan */
 BUFFER *headless;              /* @text when this search read it (to free) */
 const WpeSyntaxRule *rule;     /* the rule of the file's own window, or NULL */
 char *at;                      /* the path found through the name or the
                                   include path (heap), or NULL */
} E_DEF_SRC;

/** The text of the topmost text window: the buffer a headless read is made
    like, or NULL when the desk holds no text window. */
static BUFFER *e_def_like_buffer(void)
{
 ECNT *cn = WpeEditor;
 int i;

 for (i = cn->mxedt; i > 0; i--)
 {
  if (e_window_is_text(cn->f[i]))
   return e_window_text(cn->f[i]);
 }
 return NULL;
}

/** Read the search's rows from an open window, as it is. */
static void e_def_use_window(E_DEF_SRC *src, FENSTER *w)
{
 src->text = e_window_text(w);
 src->rule = w->c_st;
}

/**
 * e_def_read_headless - Read a file of the search that has no window.
 * @at: its path; @src: receives the rows.
 * Return: 1 when read, else 0.
 *
 * What the user gets: a search through a chain of headers opens no window for
 * any of them, so it neither stops at the window limit nor leaves them on the
 * desk; the rows are the ones a window of the file would have.
 */
static int e_def_read_headless(const char *at, E_DEF_SRC *src)
{
 BUFFER *like = e_def_like_buffer();
 FILE *fp;

 if (!like)
  return 0;
 fp = e_aopen_stream(at);
 if (!fp)
  return 0;
 src->headless = e_edit_read_headless(like, fp);
 fclose(fp);
 src->text = src->headless;
 return src->headless != NULL;
}

/**
 * e_def_source - Find the rows the search reads for a name.
 * @name: the file as written; @mode: how it may be found (E_DEF_BY_*);
 * @src: receives the rows (give them back with e_def_source_free).
 *
 * What the user gets: a window that is already open is read as it is, with
 * what was typed and not yet saved; a file from disk is read the way the
 * editor reads it, with no window.  Only the file the definition is in is
 * opened, by e_show_nm_f, once it is found.
 * Return: 1 when the name is a window or a file the search may read, else 0.
 */
static int e_def_source(const char *name, int mode, E_DEF_SRC *src)
{
 FENSTER *w = NULL;

 memset(src, 0, sizeof *src);
 if (mode & E_DEF_BY_WINDOW)
  w = e_def_window_titled(name);
 if (w)
 {
  e_def_use_window(src, w);
  return 1;
 }
 if ((mode & E_DEF_BY_NAME) && e_def_readable(name))
  src->at = wpe_path_dup(name);
 if (!src->at && (mode & E_DEF_BY_FOLDER))
  src->at = e_def_in_folders(name, e_prog.sys_include);
 if (!src->at)
  return 0;
 w = e_def_window_of_path(src->at);
 if (w)
 {
  e_def_use_window(src, w);
  return 1;
 }
 if (e_def_read_headless(src->at, src))
  return 1;
 FREE(src->at);
 src->at = NULL;
 return 0;
}

/** Give back what e_def_source made. */
static void e_def_source_free(E_DEF_SRC *src)
{
 e_buffer_shell_free(src->headless);
 FREE(src->at);
}

/**
 * e_def_rule - The language a window's definitions are read in.
 * @own: the rule of its window, or NULL; @path: its path; @inherited: the
 * rule of the file that included it, or NULL.
 *
 * What the user gets: Show Definition finds what the palette's @ list shows
 * for the file, in any language the editor highlights.  A header with no
 * rule of its own (no extension) is read with the rule of the file that
 * included it, and a file with none of its own and no includer (a yacc file,
 * a README) is read as C, as it always was.
 */
static const WpeSyntaxRule *e_def_rule(const WpeSyntaxRule *own, const char *path,
                                       const WpeSyntaxRule *inherited)
{
 const WpeSyntaxRule *rule = own;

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
 * e_def_scan_source - Read one file's rows for the asked name.
 * @sr: the search; @src: the rows; @path: the file's path; @inherited: the
 * rule of the file that included it, or NULL.
 * Return: 0 when found, else 1.
 */
static int e_def_scan_source(E_DEF_SEARCH *sr, const E_DEF_SRC *src, const char *path,
                             const WpeSyntaxRule *inherited)
{
 WpeSymRows rows = { src->text, NULL, 0 };
 const WpeSyntaxRule *rule = e_def_rule(src->rule, path, inherited);
 WpeSymbol *syms;
 size_t count;
 int cut, ret;

 if (!rule || !src->text)
  return 1;
 count = wpe_symbols_scan_buffer(src->text, rule, E_DEF_SYMBOLS_MAX, &syms, &cut);
 if (cut)
  e_def_note_cut(path);
 ret = e_def_walk(sr, path, &rows, syms, count, rule);
 if (syms)
 {
  wpe_symbols_free(syms, count);
  FREE(syms);
 }
 wpe_symbols_rows_free(&rows);
 return ret;
}

/**
 * e_find_def - Look for the definition of @name in @startfile and what it
 * includes.
 * @startfile: the source to start in; @file: receives the path of the file
 * the definition is in, WPE_PATH_SIZE bytes.
 *
 * Reads the source (an include found through the include path is kept at its
 * real path, however long the folder), then scans it.  Used when the user
 * asks for a symbol's definition and it lives in a header.
 * Return: 0 found, 1 not found, -1 not read, -2 already visited.
 */
static int e_find_def_in(E_DEF_SEARCH *sr, char *startfile, int mode,
                         const WpeSyntaxRule *inherited)
{
   E_DEF_SRC src;
   int i, ret;
   if(e_work_stop())     /* a stopped search reads no more files: it finds nothing */
      return(1);
   if(*sr->df)
   {  for(i = 0; i < (*sr->df)->anz; i++)
      if(!strcmp((*sr->df)->name[i], startfile)) return(-2);
   }
   *sr->df = e_c_add_df(startfile, *sr->df);
   if(!e_def_source(startfile, mode, &src)) return(-1);
   ret = e_def_scan_source(sr, &src, src.at ? src.at : startfile, inherited);
   e_def_source_free(&src);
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
 e_buffer_find_set(e_window_text(f), num, start, num, start + len);
 e_buffer_cursor_from(e_window_text(f), E_BUFFER_MARK_FIND_E);
 e_cursor(f, 1);
 e_buffer_find_mark_restore(e_window_text(f), num);
 e_schirm(f, 1);
}

/* What e_show_nm_run gives back when the user stopped the search: nothing was
   found and nothing is said but that it was stopped. */
#define E_SHOW_NM_STOPPED (-2)

/* The words of the search on the bottom row and in the trace, and what the row
   says when the user stopped it. */
#define E_SHOW_NM_WHAT    "Definition"
#define E_SHOW_NM_SAID    "Definition search stopped: nothing was opened."

/* The work of one Show Definition: it lasts as long as the search and no
   longer, so the "not found" box and the window it opens are not under it. */
typedef struct
{
 WpeWork work;
 int     begun;      /* the work is begun and not yet ended */
 int     stopped;    /* the user stopped it */
} EShowNm;

/** e_show_nm_end - End the work of the search, once. */
static void e_show_nm_end(EShowNm *w)
{
 if (!w->begun)
  return;
 w->begun = 0;
 w->stopped = e_work_end(&w->work);
}

/** e_def_project_there - Is the open project's file there to be searched? */
static int e_def_project_there(void)
{
 char *path = e_prj_path();
 int there = path && !access(path, 0);

 if (path)
  FREE(path);
 return(there);
}

/**
 * e_def_project_file - The path of a FILES entry, which the project names
 * from its own folder, so the search reads it from whatever folder the
 * editor is in.
 * @out/@sz: receive it; @dir: the project's folder, or NULL; @name: the entry.
 * Return: 0, or -1 when it does not fit.
 */
static int e_def_project_file(char *out, size_t sz, const char *dir,
                              const char *name)
{
 if (!dir || name[0] == DIRC)
  return(wpe_path_copy(out, sz, name));
 return(wpe_path_join(out, sz, dir, name));
}

/**
 * e_show_nm_run - Look for the definition of @name and show it.
 * @name: the name; @f: the window the search began from; @oldn, @oldname: the
 * place a next-definition search goes on from (@oldn < 0 for the first one);
 * @w: the work, begun by the caller and ended here when the search ends.
 * Return: the row shown, -1 when nothing was shown, E_SHOW_NM_STOPPED when the
 * user stopped the search.
 */
static int e_show_nm_run(char *name, FENSTER *f, int oldn, char **oldname, EShowNm *w)
{
 int i, j, ret, num, x, first = oldn < 0 ? 1 : 0, skipped = 0;
 char str[WPE_PATH_SIZE], file[WPE_PATH_SIZE];
 struct dirfile *df, *fdf = NULL;
 WpeReadOutcome why;

 e_aopen_said_too_long = 0;      /* one search, one word about a long include folder */
 e_def_cut_seen = 0;             /* and about a file the list was cut for */
#ifndef TESTSDEF
 if (e_def_project_there())
 {
  char *dir;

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
  dir = e_prj_dir();
  for (i = 0, ret = 1; i < df->anz && ret && !e_work_stop(); i++)
  {
   /* A FILES entry the system could not open is skipped, and said once. */
   if (e_def_project_file(str, sizeof str, dir, df->name[i]) != 0)
   {
    skipped = 1;
    continue;
   }
   ret = e_find_def(name, str, E_DEF_MODE_QUOTED, file, &num, &x, oldn,
     *oldname, &fdf, &first);
  }
  if (dir)
   FREE(dir);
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
  (void)e_work_stop();           /* the last look: an Esc typed during a short search still counts */
 e_show_nm_end(w);               /* the search is over: what follows says, opens and lands */
 if (ret && w->stopped)
 {
  WpeMouseRestoreShape();         /* stopped: it is not "not found" */
  return(E_SHOW_NM_STOPPED);
 }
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

/**
 * e_show_nm_f - Show the definition of @name, as a work the user can stop.
 * @name, @f, @oldn, @oldname: as e_show_nm_run.
 *
 * What the user gets: Esc ends a search through the files of a project or
 * their headers, no window opens, the row says the search was stopped (and
 * never "not found"), and the keys typed meanwhile are dropped and counted.
 * Return: the row shown, or -1 when nothing was shown.
 */
int e_show_nm_f(char *name, FENSTER *f, int oldn, char **oldname)
{
 EShowNm w;
 int num;

 w.begun = 1;
 w.stopped = 0;
 e_work_begin(&w.work, E_SHOW_NM_WHAT, WPE_WORK_DROPS_KEYS);
 num = e_show_nm_run(name, f, oldn, oldname, &w);
 e_show_nm_end(&w);                  /* a way out before the search began */
 e_work_say_end(f, num == E_SHOW_NM_STOPPED, E_SHOW_NM_SAID);
 if (num == E_SHOW_NM_STOPPED)
  return(-1);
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

/**
 * e_mbt_line_end - Move (@ii, @jj) to the end of the file's line that row
 * *@ii belongs to: its last row, past its last byte.
 * A rest of line that Beautify skips (a // comment) goes on over the rows the
 * editor wrapped, as the file has no line break there.
 */
static void e_mbt_line_end(BUFFER *b, int *ii, int *jj)
{
 int i = *ii;

 while (i + 1 < b->mxlines && wpe_row_is_continuation(b, i + 1))
  i++;
 *ii = i;
 *jj = wpe_row_len(b, i);
}

/**
 * e_mbt_raw_prefix - Whether the quote at (@i, @j) opens a raw string: it
 * follows an R, alone or after the L, u, U or u8 of a wide or UTF string.
 */
static int e_mbt_raw_prefix(BUFFER *b, int i, int j)
{
 int q = j - 2;

 if (j < 1 || wpe_row_byte(b, i, j - 1) != 'R')
  return 0;
 if (q < 0 || !isalnum1(wpe_row_byte(b, i, q)))
  return 1;
 if (strchr("LuU", wpe_row_byte(b, i, q)) != NULL)
  return q < 1 || !isalnum1(wpe_row_byte(b, i, q - 1));
 if (wpe_row_byte(b, i, q) == '8' && wpe_row_byte(b, i, q - 1) == 'u')
  return q < 2 || !isalnum1(wpe_row_byte(b, i, q - 2));
 return 0;
}

/**
 * e_mbt_raw - Skip the raw string R"delim( ... )delim" that opens at (@ii,
 * @jj): nothing in it changes, whatever rows it spans.
 * Return: 1 and (@ii, @jj) at its closing quote (at the end of the text when
 * it never closes), 0 when what follows R" is no delimiter and "(" (an
 * ordinary string then).
 */
static int e_mbt_raw(BUFFER *b, int *ii, int *jj)
{
 enum { DELIM_MAX = 16 };
 char delim[DELIM_MAX + 1];
 int i = *ii, j, n = 0, len, dn;

 for (j = *jj + 1; n <= DELIM_MAX && j < wpe_row_len(b, i)
   && wpe_row_byte(b, i, j) != '('; j++)
 {
  if (isspace(wpe_row_byte(b, i, j)) || strchr(")\\\"", wpe_row_byte(b, i, j)) != NULL)
   return 0;
  delim[n++] = (char) wpe_row_byte(b, i, j);
 }
 if (n > DELIM_MAX || j >= wpe_row_len(b, i))
  return 0;
 delim[n] = '\0';
 dn = n;
 for (j++; i < b->mxlines; i++, j = 0)
 {
  len = wpe_row_len(b, i);
  for (; j < len; j++)
  {
   if (wpe_row_byte(b, i, j) == ')' && strncmp(wpe_row_text(b, i, j + 1), delim, (size_t) dn) == 0
     && wpe_row_byte(b, i, j + 1 + dn) == '"')
   {
    *ii = i;
    *jj = j + 1 + dn;
    return 1;
   }
  }
 }
 *ii = b->mxlines - 1;
 *jj = wpe_row_len(b, *ii);
 return 1;
}

/**
 * e_mbt_str - Step over the string or character constant that opens at
 * (@ii, @jj) with the quote @c, to its closing quote.
 *
 * Nothing in it changes: a string the editor wrapped at Max. Columns goes on
 * in the row below, and a string the file itself breaks with a backslash at
 * the end of its line goes on there, and the blanks that start the next row
 * are part of the string and stay.  A raw string is skipped whole.
 */
static int e_mbt_str(BUFFER *b, int *ii, int *jj, unsigned char c, int *cmnd)
{
 int i = *ii, j = *jj + 1, bsp;

 if (*cmnd != 2)
  *cmnd = 0;
 if (c == '"' && e_mbt_raw_prefix(b, i, *jj))
 {
  int ri = i, rj = *jj;

  if (e_mbt_raw(b, &ri, &rj) == 1)
  {
   *ii = ri;
   *jj = rj;
   return(0);
  }
 }
 for (bsp = 0; ; j++)
 {
  if (j >= wpe_row_len(b, i))
  {
   if (i >= b->mxlines - 1)
    break;
   if (wpe_row_is_continuation(b, i + 1) || (bsp && wpe_row_ends_line(b, i)))
   {
    if (wpe_row_ends_line(b, i))
     bsp = 0;
    i++;
    j = -1;
    continue;
   }
   break;
  }
  if (wpe_row_byte(b, i, j) == c && !bsp)
   break;
  bsp = wpe_row_byte(b, i, j) == '\\' ? !bsp : 0;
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
   if (i < b->mxlines-1 && wpe_row_is_continuation(b, i + 1))
   {
    i++;
    j = -1;
   }
   else if (i < b->mxlines-1)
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

/*
 * The indent Beautify gives each nesting level of braces it has met.  An
 * #else goes back to the level its #if had and a case to the level just
 * inside its switch, so a level is read again after the text has closed it,
 * and in a fragment (an #else past a closing brace) a level the text never
 * reached: the record only grows, and a level not reached yet is one indent
 * deeper than the level before it.
 */
typedef struct
{
 int *indent;   /* indent[l]: the columns of the indent at level l */
 int held;      /* the levels indent holds */
 int step;      /* the columns of one indent */
} EMbtLevels;

/**
 * e_mbt_levels_hold - Make the record of @lv hold level @level, so Beautify
 * indents a fragment as it indents a whole file instead of reading past
 * its own memory.
 * Return: 0, or -1 when memory runs out (the record is unchanged).
 */
static int e_mbt_levels_hold(EMbtLevels *lv, int level)
{
 int *grown;

 if (level < lv->held)
  return 0;
 grown = REALLOC(lv->indent, (level + 1) * sizeof(int));
 if (grown == NULL)
  return -1;
 lv->indent = grown;
 for (; lv->held <= level; lv->held++)
  lv->indent[lv->held] = lv->held > 0 ? lv->indent[lv->held - 1] + lv->step : 0;
 return 0;
}

/**
 * e_mbt_level_set - Note that the rows at nesting level @level are indented
 * by @n columns.
 */
static void e_mbt_level_set(EMbtLevels *lv, int level, int n)
{
 if (e_mbt_levels_hold(lv, level) == 0)
  lv->indent[level] = n;
}

/**
 * e_mbt_level_get - The indent of the rows at nesting level @level, as the
 * text above set it; a level it never reached is one indent per level
 * deeper than the deepest it did.
 * Return: the columns, 0 when memory ran out.
 */
static int e_mbt_level_get(EMbtLevels *lv, int level)
{
 if (e_mbt_levels_hold(lv, level) != 0)
  return 0;
 return lv->indent[level];
}

/* How Beautify is named on the bottom row and in its trace, and what the row
   says when the user stopped it. */
#define E_BEAUTIFY_WORK    "Beautify"
#define E_BEAUTIFY_STOPPED "Beautify stopped: the text is unchanged."

/* What Beautify reads of the user's window before it begins: the scope and
   the tabs, the columns of an indent, the block and the cursor.  The text it
   lays out is the copy a long work owns, which has none of these. */
typedef struct
{
 int tabn;                      /* the tab width of the user's window */
 int sw, ndif;
 POINT sa, se, sb;              /* the block and the cursor */
} EBeautyPlan;

/**
 * e_mk_beauty_place - Put the user's block and cursor on the copy, at the end
 * of the pieces, before the copy is committed.
 * @b: the copy; @plan: what the user's window held before Beautify began.
 *
 * What the user gets: the record of the step carries the block and the cursor
 * the user had, so Undo and Redo of a Beautify bring back the block that was
 * marked, and deleting it afterwards takes only the text the user marked.
 */
static void e_mk_beauty_place(BUFFER *b, const EBeautyPlan *plan)
{
 POINT sa = plan->sa, se = plan->se;

 e_buffer_block_set(b, &sa, &se);
 e_buffer_cursor_set(b, plan->sb.y, plan->sb.x);
}

/**
 * e_mk_beauty_pieces - Lay out the lines of the copy @b of the text as
 * Beautify asks (the plan: @sw the scope and the tabs, @ndif the columns of
 * an indent).
 * @b, @s: the copy and its screen; @top: the row of the text its first row
 * is (0: the copy holds the whole text); @plan: an EBeautyPlan.
 *
 * The text changes in many small pieces; the action that owns the copy makes
 * them one step, or none when the user stopped it.  Asked once per row.
 */
static void e_mk_beauty_pieces(BUFFER *b, SCHIRM *s, int top, void *plan)
{
 EBeautyPlan *plan_ = plan;
 int tabn = plan_->tabn;
 int sw = plan_->sw, ndif = plan_->ndif;
 int bg, nd, m, n, i, j, k, brk, cbrk = 0, nif = 0, nic = 0;
 int nstrct = 0, cmnd, cm_sv, cont, mx_seen;
 char *tstr;
 char *bstr;
 EMbtLevels nvek = { NULL, 0, 0 };
 int *ifvekb;
 int *ifvekr;
 int *vkcs;
 int *vkcb;
 POINT sa, se, sb;

 tstr = MALLOC(sizeof(char));
 bstr = MALLOC((ndif+1)*sizeof(char));
 nvek.step = ndif;
 ifvekb = MALLOC(sizeof(int));
 ifvekr = MALLOC(sizeof(int));
 vkcs = MALLOC(sizeof(int));
 vkcb = MALLOC(sizeof(int));
 *ifvekb = 0;
 *ifvekr = 0;
 *vkcs = 0;
 *vkcb = 0;
 (void)top;                      /* the copy holds the whole text: its rows are the text's */
 sa = plan_->sa;  se = plan_->se;  sb = plan_->sb;
 if (sw & 1)
 {
  if (sw & 2)  bg = i = sb.x == 0 ? sb.y : sb.y + 1;
  else  bg = i = sa.x == 0 ? sa.y : sa.y + 1;
  nd = se.x == 0 ? se.y : se.y + 1;
  if (nd > b->mxlines) nd = b->mxlines;
 }
 else
 {
  if (sw & 2)  bg = i = sb.x == 0 ? sb.y : sb.y + 1;
  else  bg = i = 0;
  nd = b->mxlines;
 }
 if (sa.y < 0 || (sa.y == 0 && sa.x <= 0))
  n = 0;
 else
 {
  for (n = j = 0; j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++)
  {
   if (wpe_row_byte(b, i, j) == ' ') n++;
   else if (wpe_row_byte(b, i, j) == '\t')
    n += tabn - (n % tabn);
  }
 }
 tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
 for (k = 0; k < ndif; k++)
  bstr[k] = ' ';
 bstr[ndif] = '\0';
 e_mbt_level_set(&nvek, 0, n);
 mx_seen = b->mxlines;
 /* A row the layout wraps adds a row to the scope, and a row it joins takes one away. */
 for (cm_sv = 1, cmnd = 1, brk = 0; i < nd; i++, nd += b->mxlines - mx_seen, mx_seen = b->mxlines)
 {
  if (e_work_stop())
   break;                       /* the copy is given up whole: nothing of the user's text changes */
  cont = wpe_row_is_continuation(b, i);
  for (j = 0; !cont && j < wpe_row_len(b, i) && isspace(wpe_row_byte(b, i, j)); j++)
   ;
  if (i > bg && !cont)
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
       (sw & 4) ? 0 : tabn, &m);
     e_ins_nchar(b, s, tstr, 0, i, m);
     j = m;
     tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
    }
    else
    {
     e_ins_nchar(b, s, tstr, 0, i, m);
     j = m;
     if (cmnd == 0) cmnd = 1;
    }
   }
  }
  if (!cont)
  {
   if (cmnd == 0) cm_sv = cbrk ? 1 : 0;
   else cm_sv = cmnd;
   cmnd = 1;
  }
  for (; j < wpe_row_len(b, i); j++)
  {
   if (wpe_row_byte(b, i, j) == '\"')
    e_mbt_str(b, &i, &j, '\"', &cmnd);
   else if (wpe_row_byte(b, i, j) == '\'')
    e_mbt_str(b, &i, &j, '\'', &cmnd);
   else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '*')
    e_mbt_cnd(b, &i, &j, n, (sw & 4) ? 0 : tabn, &cmnd);
   else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '/')
   {
    e_mbt_line_end(b, &i, &j);
    break;
   }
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
    n = e_mbt_level_get(&nvek, brk);
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
    cmnd = 2;
   }
   else if (wpe_row_byte(b, i, j) == '#' && ispendif(wpe_row_text(b, i, 0)))
   {
    if (nif > 0) nif--;   /* an #endif that closes no #if leaves the count at none */
    cmnd = 2;
   }
   else if (wpe_row_byte(b, i, j) == '#')
   {
    cmnd = 2;
    for (j++; ; j++)
    {
     if (j >= wpe_row_len(b, i))
     {
      if (i < b->mxlines-1 && wpe_row_is_continuation(b, i + 1))
      {  i++;  j = -1;  continue;  }
      break;
     }
     if (j == wpe_row_len(b, i) - 1 && i < b->mxlines-1 && wpe_row_ends_line(b, i)
       && wpe_row_byte(b, i, j) == '\\')
     {  i++;  j = -1;  }
     else if (wpe_row_byte(b, i, j) == '\"')
      e_mbt_str(b, &i, &j, '\"', &cmnd);
     else if (wpe_row_byte(b, i, j) == '\'')
      e_mbt_str(b, &i, &j, '\'', &cmnd);
     else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '*')
      e_mbt_cnd(b, &i, &j, n, (sw & 4) ? 0 : tabn, &cmnd);
     else if (wpe_row_byte(b, i, j) == '/' && wpe_row_byte(b, i, j + 1) == '/')
     {
      e_mbt_line_end(b, &i, &j);
      break;
     }
    }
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
     if (k >= wpe_row_len(b, i)) n = e_mbt_level_get(&nvek, brk-1);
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
     n = e_buffer_col_of(b, i, j);
    n += ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
    e_mbt_level_set(&nvek, brk, n);
   }
   else if (wpe_row_byte(b, i, j) == '}')
   {
    brk--;
    cmnd = 1;
    nstrct = 0;
    if (nic > 0 && vkcb[nic] == brk - 1)
    {  n = e_mbt_level_get(&nvek, brk);  nic--;  brk--;  }
    if (brk < 0)
    {
     FREE(tstr);  FREE(bstr);  FREE(nvek.indent);
     FREE(ifvekb);  FREE(ifvekr);
     FREE(vkcs);  FREE(vkcb);
     e_mk_beauty_place(b, plan_);
     return;                    /* what was laid out so far is the answer, as it always was */
    }
    n -= ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
    for (k = j - 1; k >= 0 && isspace(wpe_row_byte(b, i, k)); k--);
    if (k < 0 && wpe_row_is_continuation(b, i))
     ;   /* the row's head is the middle of a line */
    else
    {
     e_del_nchar(b, s, k+1, i, j-1-k);
     if (k > 0)
     {  e_ins_nchar(b, s, bstr, k+1, i, ndif-1);  j = k+ndif+1;  }
     else
     {  e_ins_nchar(b, s, tstr, k+1, i, m);  j = k+m+2;  }
    }
    n = e_mbt_level_get(&nvek, brk);
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
   }
   else if (((j == 0 || !isalnum1(wpe_row_byte(b, i, j-1))) &&
     (iscase(wpe_row_text(b, i, j)) || isstatus(wpe_row_text(b, i, j)))) ||
     (nstrct > 1 && isalnum1(wpe_row_byte(b, i, j))))
   {
    if (vkcs[nic])
    {
     n = e_mbt_level_get(&nvek, vkcb[nic]+1);
     tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
     for (k = j - 1; k >= 0 && isspace(wpe_row_byte(b, i, k)); k--);
     if (k < 0 && wpe_row_is_continuation(b, i))
      ;   /* the row's head is the middle of a line */
     else
     {
      e_del_nchar(b, s, k+1, i, j-1-k);
      if (k > 0)
      {  e_ins_nchar(b, s, bstr, k+1, i, ndif-1);  j = k+ndif+1;  }
      else
      {  e_ins_nchar(b, s, tstr, k+1, i, m);  j = k+m+2;  }
     }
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
      n = e_buffer_col_of(b, i, j);
     }
    }
    else if (nstrct == 2)
     e_ins_nchar(b, s, bstr, j, i, ndif);
    else
     j--;
    n += ndif;
    tstr = e_mbt_mk_sp(tstr, n, (sw & 4) ? 0 : tabn, &m);
    e_mbt_level_set(&nvek, brk, n);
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
 FREE(nvek.indent);  FREE(tstr);  FREE(bstr);
 FREE(ifvekb);  FREE(ifvekr);
 FREE(vkcs);  FREE(vkcb);
 e_mk_beauty_place(b, plan_);
}

/* Room a line may gain on the copy Beautify lays out unwrapped: its new indent, and a
   few blanks at each brace and label.  A line that gains more wraps there. */
#define E_BEAUTY_ROOM 1024
/* Each row of that copy has room for its width, so one very long line in a text of many
   lines would ask for gigabytes.  Over this many bytes the copy is narrower than the
   line, which is laid out by rows then; how wide hangs on the size of the text and never
   on Max. Columns. */
#define E_BEAUTY_COPY_MAX (64 * 1024 * 1024)

/* The column row @y ends at when it starts at column @col. */
static int e_beauty_row_end(const BUFFER *b, int y, int col)
{
 return(wpe_bytes_end_col(wpe_row_from(b, y, 0), wpe_row_len(b, y), col,
                          e_buffer_row_width(b).tabn, 0));
}

/* The cells of the longest line of @b when one of them wraps, else 0. */
static int e_beauty_longest_line(const BUFFER *b)
{
 int y, len = 0, longest = 0, wraps = 0;

 for (y = 0; y < b->mxlines; y++)
 {
  len = e_beauty_row_end(b, y, len);
  if (longest < len)
   longest = len;
  if (wpe_row_ends_line(b, y))
   len = 0;
  else if (y < b->mxlines - 1)
   wraps = 1;
 }
 return(wraps ? longest : 0);
}

/* How wide the copy of @b is whose longest line has @longest cells. */
static int e_beauty_copy_width(const BUFFER *b, int longest)
{
 int lines = e_buffer_line_of_row(b, b->mxlines - 1) + 1, width = longest + E_BEAUTY_ROOM;

 if (width > E_BEAUTY_COPY_MAX / lines)
  width = E_BEAUTY_COPY_MAX / lines;
 return(width > b->mx.x ? width : b->mx.x);
}

/* The place @p of @from as a place of @to, where the same lines stand on other rows. */
static POINT e_beauty_place(const BUFFER *from, POINT p, const BUFFER *to)
{
 WpeLinePlace lp;
 POINT out = p;

 if (p.y < 0)
  return(p);
 e_buffer_file_place(from, &p, &lp);
 e_buffer_row_place(to, &lp, &out);
 return(out);
}

/* Where a marker stands, in words the layout does not change: its line, and the
   characters that are no blanks in front of it there. */
typedef struct
{
 int line;                      /* -1: not set */
 int solid;
} EBeautyMark;

static int e_beauty_blank(int c)
{
 return(c == ' ' || c == '\t');
}

/* Note the markers of @b in @at. */
static void e_beauty_marks_note(BUFFER *b, EBeautyMark *at)
{
 const POINT *pt = e_window_screen(b->f)->pt;
 int n, y, x;

 for (n = 0; n < E_MARKERS; n++)
 {
  at[n].line = -1;
  at[n].solid = 0;
  if (pt[n].y < 0 || pt[n].y >= b->mxlines)
   continue;
  at[n].line = e_buffer_line_of_row(b, pt[n].y);
  for (y = wpe_line_first_row(b, pt[n].y); y <= pt[n].y; y++)
   for (x = 0; x < wpe_row_len(b, y) && (y < pt[n].y || x < pt[n].x); x++)
    at[n].solid += !e_beauty_blank(wpe_row_byte(b, y, x));
 }
}

/* Put the markers noted in @at on their characters in the text laid out. */
static void e_beauty_marks_back(BUFFER *b, const EBeautyMark *at)
{
 int n, y, x, last, left;

 for (n = 0; n < E_MARKERS; n++)
 {
  if (at[n].line < 0)
   continue;
  y = e_buffer_row_of_line(b, at[n].line);
  last = wpe_line_last_row(b, y);
  for (x = 0, left = at[n].solid; ; x++)
  {
   while (x >= wpe_row_len(b, y) && y < last)
   {
    y++;
    x = 0;
   }
   if (x >= wpe_row_len(b, y))
    break;
   if (e_beauty_blank(wpe_row_byte(b, y, x)))
    continue;
   if (left == 0)
    break;
   left--;
  }
  e_buffer_markers_put_at(b, 1U << n, y, x);
 }
}

/* Lay the text of @b out on @wide, whose rows are its lines, and put the result into
   the user's text as one change.  Return: as e_edit_action_run. */
static int e_beauty_on_lines(BUFFER *b, BUFFER *wide, EBeautyPlan *plan)
{
 EBeautyPlan on_lines = *plan;
 EBeautyMark marks[E_MARKERS];
 char *text = e_eol_buffer_text(b);
 int r = E_BUFFER_NOMEM;

 if (text != NULL)
  r = e_eol_replace_all(wide, text, E_BUFFER_STEP_COVERED, E_EOL_ROWS);
 free(text);
 if (r != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 on_lines.sa = e_beauty_place(b, plan->sa, wide);
 on_lines.se = e_beauty_place(b, plan->se, wide);
 on_lines.sb = e_beauty_place(b, plan->sb, wide);
 e_mk_beauty_pieces(wide, e_window_screen(wide->f), 0, &on_lines);
 if (wide->refusals > 0)
  return(E_BUFFER_NOMEM);
 if (e_work_finish())
  return(E_BUFFER_STOPPED);
 if ((text = e_eol_buffer_text(wide)) == NULL)
  return(E_BUFFER_NOMEM);
 e_beauty_marks_note(b, marks);
 r = e_eol_replace_all(b, text, E_BUFFER_STEP_NEW, E_EOL_ROWS);
 free(text);
 if (r != E_BUFFER_OK)
  return(r);
 e_beauty_marks_back(b, marks);
 plan->sa = e_beauty_place(wide, on_lines.sa, b);
 plan->se = e_beauty_place(wide, on_lines.se, b);
 plan->sb = e_beauty_place(wide, on_lines.sb, b);
 return(r);
}

/**
 * e_beauty_run - Lay the text of @b out as @plan says, as one change made whole or
 * not at all.
 *
 * What the user gets: the layout does not hang on Max. Columns.  Where a line wraps,
 * the text is laid out on a copy with each line on one row; the layout reads rows,
 * and a row's start in the middle of a line is no start for it.
 * Return: as e_edit_action_run; @plan has the block and the cursor on the new rows.
 */
static int e_beauty_run(BUFFER *b, EBeautyPlan *plan)
{
 BUFFER *wide;
 int r, longest = e_beauty_longest_line(b);

 if (longest == 0)
  /* The copy holds the text from its first row to its last: the layout runs past a string or
     a comment to the end of it, so no row below the block may be left out. */
  return(e_edit_action_run(b, 0, b->mxlines - 1, E_BUFFER_FAULT_NONE, E_BEAUTIFY_WORK,
                           e_mk_beauty_pieces, plan));
 wide = e_buffer_shell_new(b, e_beauty_copy_width(b, longest));
 if (wide == NULL)
  return(E_BUFFER_NOMEM);
 e_buffer_step_begin(b);
 r = e_beauty_on_lines(b, wide, plan);
 e_buffer_step_end(b);
 e_buffer_shell_free(wide);
 return(r);
}

/**
 * e_mk_beauty - Beautify the text of window @f: the whole file, the block or
 * the part below the cursor, with indents of @ndif columns.
 * @sw: bit 1 the block, bit 2 from the cursor, bit 4 no tabs.
 *
 * Every change of the layout is one step, so a single Ctrl-U gives back
 * the text as it was before Beautify, however many lines it changed.  When
 * memory cannot keep the record of the first change, nothing is changed.
 * Return: 0.
 */
int e_mk_beauty(int sw, int ndif, FENSTER *f)
{
 BUFFER *b;
 SCHIRM *s;
 EBeautyPlan plan;
 WpeWork work;
 char said[E_SAY_STOPPED_ROOM];
 POINT before, left;
 int made, fault;

 /* Beautify asks before reserving memory, so a closed window only says why. */
 f = e_edit_window(f, "Beautify block");
 if (f == NULL)
  return(0);
 b = e_window_text(f);
 before = b->b;
 s = e_window_screen(f);
 plan.tabn = f->ed->tabn;  plan.sw = sw;  plan.ndif = ndif;
 plan.sa = s->mark_begin;  plan.se = s->mark_end;  plan.sb = b->b;
 WpeMouseChangeShape(WpeWorkingShape);
 e_work_begin(&work, E_BEAUTIFY_WORK, 0);
 e_buffer_step_begin(b);
 fault = e_buffer_test_fault_enter(E_BUFFER_FAULT_BEAUTIFY);
 made = e_beauty_run(b, &plan);
 e_buffer_test_fault_leave(fault);
 e_work_end(&work);
 if (made == E_BUFFER_OK)
 {
  e_buffer_block_carry(b, &plan.sa, &plan.se);          /* the user's block and cursor, as before it */
  e_buffer_cursor_set(b, plan.sb.y, plan.sb.x);
  left = b->b;
  e_buffer_cursor_view_keep(b, e_buffer_step_pieces(b), &before, &left);
 }
 e_buffer_step_end(b);
 if (made == E_BUFFER_STOPPED)
 {
  e_work_stopped_line(said, sizeof said, E_BEAUTIFY_STOPPED);
  e_status_say_until_key(f, said);
 }
 else if (made == E_BUFFER_NOMEM)
  e_status_keep_nomem(E_BEAUTIFY_WORK);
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

