/* we_mouse.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "we_buffer.h"
#include "we_thumb.h"
#include "we_lineend.h"
#include "we_fit.h"
#include "we_render.h"
#include "we_paint.h"
#include "we_mousedrain.h"

#if  MOUSE

#include "makro.h"

/* Highest column the legacy X10 mouse encoding can report (a coordinate is
   sent as one byte with a +32 bias, so 255-32 = 223).  Past that we must turn
   on SGR 1006 extended reporting, which is not byte-limited. */
#define MOUSE_X10_MAX_COL 223

/* xterm private modes for console mouse tracking: 1000 reports button
   presses and releases, which a terminal that has no 1002 still honours,
   1002 adds the drags, 1006 switches the reports to SGR encoding (no
   223-column cap, readable without terminfo).  OSC 22 picks the pointer
   shape: "default" is the arrow, an empty name pops back to the terminal's
   own pointer. */
#define TERM_MOUSE_CLICK_TRACKING_ON   "\033[?1000h"
#define TERM_MOUSE_CLICK_TRACKING_OFF  "\033[?1000l"
#define TERM_MOUSE_BUTTON_TRACKING_ON  "\033[?1002h"
#define TERM_MOUSE_BUTTON_TRACKING_OFF "\033[?1002l"
#define TERM_MOUSE_SGR_REPORTS_ON      "\033[?1006h"
#define TERM_MOUSE_SGR_REPORTS_OFF     "\033[?1006l"
#define TERM_POINTER_SHAPE_ARROW       "\033]22;default\a"
#define TERM_POINTER_SHAPE_RESET       E_T_POINTER_SHAPE_RESET_STR

int e_mouse_cursor();
void e_scroll_drag_v(FENSTER *f);
void e_scroll_drag_h(FENSTER *f);
static void e_scroll_drag_end_cursor(FENSTER *f);

/**
 * e_mouse_tracking_enable - Ask the terminal to report the mouse.
 *
 * Written by the terminal owner's mode switch (e_t_private_modes_on) and by
 * the Run loop's resume, and by nothing else: the terminal gets its mouse
 * modes from one place, so a display with no terminal never writes them.
 */
void e_mouse_tracking_enable(void)
{
#if MOUSE
#ifdef NCURSES
 mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
 /* Enable click tracking, then button-event tracking, then ALWAYS request
    SGR (1006) extended coordinates -- not just past 223 columns.  SGR is
    what every modern terminal speaks, has no 223 cap, and lets the
    terminfo-independent SGR parser in we_keydec.c (the mouse report state) work on
    terminals whose curses cannot decode mouse input itself (FreeBSD's
    termcap, OpenBSD's base curses).  On ncurses-with-SGR systems (Linux,
    NetBSD pkgsrc) this is harmless: ncurses already enabled SGR and folds
    the reports into KEY_MOUSE before the parser ever sees them. */
 printf(TERM_MOUSE_CLICK_TRACKING_ON);
 printf(TERM_MOUSE_BUTTON_TRACKING_ON);
 printf(TERM_MOUSE_SGR_REPORTS_ON);
 /* Ask the terminal to show an arrow pointer instead of the text I-beam while
    mouse tracking is active (OSC 22, kitty extension also honoured by iTerm2
    and foot).  The shape names follow CSS, so "default" is the arrow and
    "pointer" is the hyperlink hand -- we want the arrow.  Terminal.app
    ignores unknown OSCs so this is a no-op there. */
 printf(TERM_POINTER_SHAPE_ARROW);
 fflush(stdout);
#endif
#endif
}

/**
 * e_mouse_tracking_disable - Give the terminal's mouse back.
 *
 * The reverse of e_mouse_tracking_enable, called from the same two places.
 */
void e_mouse_tracking_disable(void)
{
#if MOUSE
#ifdef NCURSES
 /* Empty payload (not "default", which is the CSS arrow) pops back to the
    terminal's own configured cursor on exit. */
 printf(TERM_POINTER_SHAPE_RESET);
 printf(TERM_MOUSE_SGR_REPORTS_OFF);
 printf(TERM_MOUSE_BUTTON_TRACKING_OFF);
 printf(TERM_MOUSE_CLICK_TRACKING_OFF);
 fflush(stdout);
#endif
#endif
}

#if MOUSE
#ifdef NCURSES
/**
 * e_mouse_pull_curses - Read one event from curses' mouse queue.
 * @arg: unused.
 *
 * Lets the bounded drain (wpe_mouse_drain) work on the real queue.  An event
 * with no button state is reported as empty, which is how OpenBSD's curses
 * answers once its queue has run dry.
 *
 * Return: 1 real event, 0 empty event, -1 queue empty.
 */
static int e_mouse_pull_curses(void *arg)
{
 MEVENT mev;
 (void)arg;
 if (getmouse(&mev) != OK)
  return -1;
 if (mev.bstate == 0)
  return 0;
 return 1;
}
#endif
#endif

/**
 * e_mouse_flush - Forget the mouse events that came while a box was open.
 *
 * After an Options box or a message closes, clicks made over it must not
 * act on the editor underneath.  The terminal's queue is emptied only on
 * the terminal; a graphical display has no terminal to read.  The mouse
 * modes are not touched here: the terminal owner switched them on when it
 * took the terminal, and nothing since has switched them off.
 */
void e_mouse_flush(void)
{
#if MOUSE
#ifdef NCURSES
 if (!WpeIsXwin())
  wpe_mouse_drain(e_mouse_pull_curses, NULL);
#endif
 { extern int g_mouse_buttons;
   g_mouse_buttons = 0;
 }
 { extern struct mouse e_mouse;
   e_mouse.k = 0;
   e_mouse.b = 0;
 }
#endif
}

/**
 * e_window_key - The key that brings window number @i of the desk to the front.
 * @cn: the desk
 * @i: the window's place in the desk's list
 *
 * What the user gets: a click on a window behind a list or the file manager
 * raises it, as pressing the window's own number key does.
 * Return: the Alt-digit key for windows 1 to 9, the key of the Window
 * menu's later entries beyond.
 */
static int e_window_key(ECNT *cn, int i)
{
 return(wpe_window_switch_code(cn->edt[i]));
}

/**
 * e_key_after_release - Hand back the key a click asks for once the button is up.
 * @what: what the click is, for the hold's name in the trace
 * @key: the key the click asks for
 * @cut: what to hand back when the hold was cut short
 *
 * What the user gets: a click on the menu bar row, or on another window
 * behind a list, acts when the button is let go like every other click, and
 * while it is down the editor serves its loop (a request to end it, a build
 * that ended) instead of answering the same click again and again.  A hold
 * that a new size, another window on top or a lost display ended is not the
 * user's click: nothing is acted on.
 * Return: @key after a release, @cut otherwise.
 */
static int e_key_after_release(const char *what, int key, int cut)
{
 if (!e_hold_until_release(what))
  return(cut);
 return(key);
}

/*     mouse main menu control */
int e_m1_mouse()
{
 extern struct mouse e_mouse;
 extern OPT opt[];
 extern int e_mn_men;
 int c, n;

 if (e_mouse.y == MAXSLNS-1) c = e_m3_mouse();
 else if (e_mouse.y != 0) c = WPE_ESC;
 else
 {
  for (n = 1; n < MENOPT; n++)
   if (e_mouse.x < opt[n].x-e_mn_men) break;
  c = opt[n-1].as;
 }
 return(c);
}

/*   mouse options box control */
int e_m2_mouse(int xa, int ya, int xe, int ye, OPTK *fopt)
{
 extern struct mouse e_mouse;
 int c;

 if (e_mouse.y == MAXSLNS) c = e_m3_mouse();
 else if (e_mouse.y == 0)
  return(e_m1_mouse());  /* the press opens that title's menu, which follows the button */
 else if (e_mouse.x <= xa || e_mouse.x >= xe || e_mouse.y <= ya ||
   e_mouse.y >= ye)
  c = WPE_ESC;
 else  c = fopt[e_mouse.y-ya-1].o;
 if (!e_hold_until_release("a click in a menu"))
  return(0);
 return(c);
}

/*      Mouse assistant bar control       */
int e_m3_mouse()
{
 extern WOPT *blst;
 extern struct mouse e_mouse;
 extern int nblst;
 WpeBarView view;
 int i, last;

 /* A click on another row is not a click on the bar. */
 if (e_mouse.y != MAXSLNS-1)
  return(WPE_ESC);
 /* A click a key, a new size or another window cut short chooses nothing:
    the caller must not read it as an Escape that closes the window. */
 if (!e_hold_until_release("a click on the status row"))
  return(0);
 /* The row shows a path or a line the editor said: no entry of the bar is
    under the click. */
 if (!e_status_shows_hints())
  return(WPE_ESC);
 e_bar_view(blst, nblst, e_status_bar_limit(), &view);   /* the entries that are drawn, where they stand */
 if (view.n == 0)
  return(0);                                              /* no bar, so no entry is under the click */
 for(i = 1; i < view.n; i++)
  if(e_mouse.x < view.x[i]) return(blst[view.idx[i-1]].as);
 last = view.n - 1;
 if (e_mouse.x <= view.x[last] + (int)strlen(blst[view.idx[last]].t))
  return(blst[view.idx[last]].as);
 return(WPE_ESC);
}

/*   mouse errors box control */
int e_er_mouse(int x, int y, int xx, int yy)
{
 extern struct mouse e_mouse;

 if (!e_hold_until_release("a click on an error box"))
  return(0);
 if (y == e_mouse.y && x == e_mouse.x) return (WPE_CR);
 if (yy == e_mouse.y && xx-1 <= e_mouse.x && xx+4 >= e_mouse.x)
  return (WPE_CR);
 return(0);
}

/*   mouse messages box control */
int e_msg_mouse(int x, int y, int x1, int x2, int yy)
{
 extern struct mouse e_mouse;

 if (!e_hold_until_release("a click on a message box"))
  return(0);
 if (y == e_mouse.y && x == e_mouse.x) return (WPE_CR);
 if (yy == e_mouse.y)
 {
  if (x1-1 <= e_mouse.x && x1+5 >= e_mouse.x) return ('Y');
  if (x2-1 <= e_mouse.x && x2+5 >= e_mouse.x) return (WPE_ESC);
  if ((x1=(x1+x2)/2 - 1) <= e_mouse.x && x1+5 >= e_mouse.x) return ('N');
 }
 return(0);
}

static int e_hit_close_button(FENSTER *f)
{
 extern struct mouse e_mouse;
 if (e_mouse.y != f->a.y) return 0;
 return e_mouse.x >= f->e.x - 3 && e_mouse.x <= f->e.x - 1;
}

static int e_hit_maximize_button(FENSTER *f)
{
 extern struct mouse e_mouse;
 if (e_mouse.y != f->a.y) return 0;
 return e_mouse.x == f->e.x - 4;
}

int e_rahmen_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 int c = 1;

 if (e_hit_close_button(f))
  c = WPE_ESC;
 else if (e_hit_maximize_button(f))
  e_ed_zoom(f);
 else if (e_mouse.x == f->a.x && e_mouse.y == f->a.y) e_eck_mouse(f, 1);
 else if (e_mouse.x == f->e.x && e_mouse.y == f->a.y) e_eck_mouse(f, 2);
 else if (e_mouse.x == f->e.x && e_mouse.y == f->e.y) e_eck_mouse(f, 3);
 else if (e_mouse.x == f->a.x && e_mouse.y == f->e.y) e_eck_mouse(f, 4);
 else if (e_mouse.y == f->a.y && e_mouse.x > f->a.x && e_mouse.x < f->e.x)
  e_eck_mouse(f, 0);
 else c = 0;
 if (!e_hold_until_release("a click on a window frame"))
  return(0);
 return(c);
}

int WpeMngMouseInFileManager(FENSTER * f)
{
  extern struct mouse e_mouse;
  ECNT           *cn = f->ed;
  FLBFFR         *b = e_window_files(f);
  int             i, c = 0;

  if(e_mouse.y == 0)
    return(e_key_after_release("a click on the menu bar", AltBl, 0));
  else if(e_mouse.y == MAXSLNS - 1)
    return(e_m3_mouse());
  else if(e_mouse.x < f->a.x || e_mouse.x > f->e.x
          || e_mouse.y < f->a.y || e_mouse.y > f->e.y)
  {
    for(i = cn->mxedt; i > 0; i--)
    {
      if(e_mouse.x >= cn->f[i]->a.x && e_mouse.x <= cn->f[i]->e.x
         && e_mouse.y >= cn->f[i]->a.y && e_mouse.y <= cn->f[i]->e.y)
      {
        return(e_key_after_release("a click on another window",
                                   e_window_key(cn, i), 0));
      }
    }
  }
  else if(e_hit_close_button(f))
    c = WPE_ESC;            /* close [X] at xe-2: dismiss the dialog */
  else if(e_mouse.x == f->a.x && e_mouse.y == f->a.y)
    e_eck_mouse(f, 1);
  else if(e_mouse.x == f->e.x && e_mouse.y == f->a.y)
    e_eck_mouse(f, 2);
  else if(e_mouse.x == f->e.x && e_mouse.y == f->e.y)
    e_eck_mouse(f, 3);
  else if(e_mouse.x == f->a.x && e_mouse.y == f->e.y)
    e_eck_mouse(f, 4);
  else if(e_mouse.y == f->a.y && e_mouse.x > f->a.x
          && e_mouse.x < f->e.x)
    e_eck_mouse(f, 0);
  else
  {
    c = WpeFileManagerHintKey(f, e_mouse.x, e_mouse.y);   /* the words drawn on the key row */
    if(b->sw == 0 && NUM_LINES_ON_SCREEN > 19)
    {
      if(e_mouse.y == f->e.y - 2 && e_mouse.x >= f->a.x + 3
         && e_mouse.x <= f->a.x + 8)
        c = AltM;
      else if(e_mouse.y == f->e.y - 2 && NUM_COLS_ON_SCREEN >= 21 &&
              e_mouse.x >= f->a.x + 12 && e_mouse.x <= f->a.x + 19)
        c = AltR;
      else if(e_mouse.y == f->e.y - 2 && NUM_COLS_ON_SCREEN >= 30 &&
              e_mouse.x >= f->a.x + 23 && e_mouse.x <= f->a.x + 28)
        c = AltL;
      else if(e_mouse.y == f->e.y - 2 && NUM_COLS_ON_SCREEN >= 39 &&
              e_mouse.x >= f->a.x + 32 && e_mouse.x <= f->a.x + 37)
        c = AltO;
      else if(e_mouse.y == f->e.y - 2 && NUM_COLS_ON_SCREEN >= 48 &&
              e_mouse.x >= f->a.x + 41 && e_mouse.x <= f->a.x + 46)
        c = AltE;
    }

    if(e_mouse.y == e_fm_field_row(f) && e_mouse.x >= f->a.x + b->xfa
       && e_mouse.x <= f->a.x + b->xfa + b->xfd)
      c = AltN;
    else if(e_mouse.y == e_fm_field_row(f) && e_mouse.x >= f->a.x + b->xda
            && e_mouse.x <= f->a.x + b->xda + b->xdd)
      c = AltD;
    else if(e_mouse.y >= b->fw->ya && e_mouse.y <= b->fw->ye
            && e_mouse.x >= b->fw->xa && e_mouse.x <= b->fw->xe)
      c = AltF;
    else if(e_mouse.y >= b->dw->ya && e_mouse.y <= b->dw->ye
            && e_mouse.x >= b->dw->xa && e_mouse.x <= b->dw->xe)
      c = AltT;
  }
  if(!e_hold_until_release("a click in the file manager"))
    return(0);
  return(c);
}

/**
 * WpeDragTarget - The path a dragged file gets in the window it is dropped on.
 * @f: the file manager the drag started in (where the box is shown);
 * @tmp/@n: receive the path; @dirct: the folder of the window dropped on;
 * @name: the dragged file's name.
 *
 * A folder and a name that each fit the system can still be too long
 * together.  The drop then does nothing and the user is told so, instead of
 * the file going to a path that is not the one they dropped it on.
 * Return: 0, or -1 when the path does not fit (the box was shown).
 */
static int WpeDragTarget(FENSTER *f, char *tmp, size_t n, const char *dirct, const char *name)
{
  char            msg[WPE_PATH_MSG_MAX];

  if(wpe_path_join(tmp, n, dirct, name) == 0)
    return(0);
  wpe_path_say_too_long(msg, sizeof msg, "target file");
  e_error(msg, 0, f->fb);
  return(-1);
}

int WpeMouseInFileDirList(int k, int sw, FENSTER * f)
{
  extern struct mouse e_mouse;
  ECNT           *cn = f->ed;
  FLBFFR         *b = e_window_files(f);
  int             i;
  char            tmp[WPE_PATH_SIZE];

  if(e_mouse.x >= f->a.x && e_mouse.x <= f->e.x
     && e_mouse.y >= f->a.y && e_mouse.y <= f->e.y)
    return(0);
  for(i = cn->mxedt - 1; i > 0; i--)
  {
    if(e_mouse.x >= cn->f[i]->a.x && e_mouse.x <= cn->f[i]->e.x
       && e_mouse.y >= cn->f[i]->a.y && e_mouse.y <= cn->f[i]->e.y)
      break;
  }
  if(i <= 0)
    return(0);
  if(sw)
  {
    char *subdir = e_fm_tree_subdir(b);

    /* A drag that starts on one of the ancestor rows names no folder. */
    if(subdir == NULL)
      return(0);
    if(WpeDragTarget(f, tmp, sizeof tmp, cn->f[i]->dirct, subdir) != 0)
      return(0);
#ifndef DJGPP
    if(k == -2)
      e_copy(subdir, tmp, f);
    else if(k == -4)
      e_link(subdir, tmp, f);
#else
    if(k == -4)
      e_copy(subdir, tmp, f);
#endif
    else
      e_rename(subdir, tmp, f);
    freedf(b->cd);
    freedf(b->dw->df);
    freedf(b->dd);
    b->dd = WpeFolderTreeRead(f, b, SUDIR);
    b->cd = WpeCreateWorkingDirTree(f->save, cn);  /* ??? cn */
    b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);
    b->dw->nf = b->cd->anz - 1;
    b->dw->ia = b->dw->ja = 0;
    e_pr_file_window(b->dw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
  }
  else
  {
    if(WpeDragTarget(f, tmp, sizeof tmp, cn->f[i]->dirct, b->df->name[b->fw->nf]) != 0)
      return(0);
#ifndef DJGPP
    if(k == -2)
      e_copy(b->df->name[b->fw->nf], tmp, f);
    else if(k == -4)
      e_link(b->df->name[b->fw->nf], tmp, f);
#else
    if(k == -4)
      e_copy(b->df->name[b->fw->nf], tmp, f);
#endif
    else
      e_rename(b->df->name[b->fw->nf], tmp, f);
    freedf(b->df);
    freedf(b->fw->df);
    WpeFileListFill(&b->df, b->fw, b->rdfile, wpe_fm_flopt(f) & FM_SHOW_HIDDEN_DIRS ? 1 : 0, wpe_fm_flopt(f) >> 9, cn);
    b->fw->ia = b->fw->nf = 0;
    b->fw->ja = b->fw->srcha;
    e_pr_file_window(b->fw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
  }
  return(e_window_key(cn, i));
}


/*  File Window  */
char *e_gt_btstr(int x, int y, int n, char *buffer)
{
 if (y < 0 || y >= MAXSLNS || x < 0) return(buffer);
 if (x + n > MAXSCOL) n = MAXSCOL - x;
 if (n > 0)
  memcpy(buffer, &schirm[y * MAXSCOL + x], n * sizeof(SCREENCELL));
 return(buffer);
}

char *e_pt_btstr(int x, int y, int n, char *buffer)
{
 if (y < 0 || y >= MAXSLNS || x < 0) return(buffer);
 if (x + n > MAXSCOL) n = MAXSCOL - x;
 if (n > 0)
  memcpy(&schirm[y * MAXSCOL + x], buffer, n * sizeof(SCREENCELL));
 return(buffer);
}

/* A file name carried by the pointer: the cells it is drawn in, and the
   screen it hides while it is over it. */
typedef struct
{
 FLWND *fw;
 int sw;           /* the list can carry a name (the file manager's, not a dropdown's) */
 int xa, ya;       /* the cell the press was on */
 int xdif;         /* how far the name's first cell is left of the pointer */
 int xn, yn;       /* where the name is drawn now */
 int c;            /* the first byte of the name inside the row */
 int clen;         /* the name's bytes inside the row, up to a blank */
 int mlen;         /* the name's width in cells (not bytes) */
 char *file;       /* the name as cells */
 char *bgrd;       /* the screen under it */
 int carrying;     /* the name has left its row and follows the pointer */
 int opened;       /* the name is a file of the window already: it is opened, not carried */
} EFlCarry;

/**
 * e_fl_name_start - Find where the name under a press starts and how wide it is.
 * @d: the carry; its list window and press cell are set.
 *
 * Sets the first cell of the name inside its row, the offset of the pointer
 * from it and the name's width, and takes the two cell buffers the carry
 * draws with.
 */
static void e_fl_name_start(EFlCarry *d)
{
 extern struct mouse e_mouse;
 FLWND *fw = d->fw;
 const char *name = fw->df->name[fw->nf];
 int c;

 d->xdif = e_mouse.x - fw->xa;
 if (fw->srcha >= 0)
  c = fw->srcha;
 else
 {
  c = e_tree_name_at(name);
 }
 d->c = c;
 for (d->clen = 0; name[c + d->clen] && name[c + d->clen] != ' '; d->clen++)
  ;
 d->mlen = wpe_fit_span_cells(name + c, d->clen);
 if (d->mlen < 1)
  d->mlen = 1;
 d->file = MALLOC(d->mlen * sizeof(SCREENCELL));
 d->bgrd = MALLOC(d->mlen * sizeof(SCREENCELL));
}

/**
 * e_fl_name_lift - The name leaves its row: it is drawn at the pointer.
 * @d: the carry; the pointer is on a cell other than the press.
 *
 * A name that is already a file of the window is opened by the release
 * instead of carried; any other name is lifted off the list and follows the
 * pointer until the release.  What is carried is the cells the name is drawn
 * in, so a letter above ASCII travels as the letter and not as its bytes.
 */
static void e_fl_name_lift(EFlCarry *d, int x, int y)
{
 FLWND *fw = d->fw;
 SCREENCELL *cells = (SCREENCELL *)d->file;

 if (fw->srcha < 0)
 {
  FLBFFR *b = e_window_files(fw->f);

  if (b->cd->anz > fw->nf)
  {
   d->opened = 1;
   return;
  }
  d->xdif -= (d->c + 1);
 }
 d->mlen = wpe_cells_of_text(cells, d->mlen, fw->df->name[fw->nf] + d->c,
                             fw->f->fb->fz.fb);
 d->xn = x;
 d->yn = y;
 e_gt_btstr(x - d->xdif, y, d->mlen, d->bgrd);
 d->carrying = 1;
}

/**
 * e_fl_name_follow - One step of a file name carried by the pointer.
 * @ctx: the carry; @x, @y: the cell the pointer is on.
 *
 * What the user sees: the name goes with the pointer, and the screen it
 * covered is put back behind it.
 */
static void e_fl_name_follow(void *ctx, int x, int y)
{
 EFlCarry *d = (EFlCarry *)ctx;

 if (d->opened)
  return;
 if (!d->carrying)
 {
  if (!d->sw || (x == d->xa && y == d->ya))
   return;
  e_fl_name_lift(d, x, y);
  if (d->opened)
   return;
 }
 e_pt_btstr(d->xn - d->xdif, d->yn, d->mlen, d->bgrd);
 d->xn = x;
 d->yn = y;
 e_gt_btstr(x - d->xdif, y, d->mlen, d->bgrd);
 e_pt_btstr(x - d->xdif, y, d->mlen, d->file);
 e_refresh();
}

/**
 * e_fl_name_press - A press on the name of the list's current entry.
 * @sw: the list can carry a name; @k: the key of the press; @fw: the list.
 *
 * What the user gets: a click acts when the button is let go (opens the
 * entry, or the key of the click's button), and a name dragged off its row
 * follows the pointer and is handed back as the click's key where it is let
 * go, the screen under it put back.  A name that is a file of the window
 * is opened instead.  A new size, another window on top, a key or a lost
 * display ends the drag and chooses nothing.
 * Return: the key to act on, 0 when nothing is to be done.
 */
static int e_fl_name_press(int sw, int k, FLWND *fw)
{
 extern struct mouse e_mouse;
 EFlCarry d;
 EHoldWhy why;
 int ret;

 memset(&d, 0, sizeof(d));
 d.fw = fw;
 d.sw = sw;
 d.xa = e_mouse.x;
 d.ya = e_mouse.y;
 e_fl_name_start(&d);
 why = e_hold_follow("a file name dragged in a list", E_HOLD_ON_EVENT,
                     e_fl_name_follow, &d);
 if (why != E_HOLD_END_RELEASE)
  ret = 0;
 else if (d.carrying)
  ret = k;
 else if (d.opened)
  ret = WPE_CR;
 else if (sw && k == -2)
  ret = AltU;
 else if (sw && k == -4)
  ret = AltM;
 else
  ret = WPE_CR;
 if (d.carrying && !e_hold_why_is_desk_change(why))
  e_pt_btstr(d.xn - d.xdif, d.yn, d.mlen, d.bgrd);
 FREE(d.file);
 FREE(d.bgrd);
 return(ret);
}

int fl_wnd_mouse(sw, k, fw)
     int sw;
     int k;
     FLWND *fw;
{
   extern struct mouse e_mouse;
   if(e_mouse.x == fw->xe && e_mouse.y >= fw->ya && e_mouse.y < fw->ye)
   {  fw->nf = e_lst_mouse(fw->xe, fw->ya, fw->ye-fw->ya, 0,
						fw->df->anz, fw->nf);
      return(0);
   }
   else if(e_mouse.y == fw->ye && e_mouse.x >= fw->xa && e_mouse.x < fw->xe)
   {  fw->ja = e_lst_mouse(fw->xa, fw->ye, fw->xe-fw->xa, 1,
				e_fl_sel_len(fw), fw->ja);
      return(0);
   }
   else if(e_mouse.y >= fw->ya && e_mouse.y < fw->ye &&
			 e_mouse.x >= fw->xa && e_mouse.x < fw->xe)
   {  if(fw->nf == e_mouse.y - fw->ya + fw->ia
		 && e_mouse.y - fw->ya + fw->ia < fw->df->anz)
      {  return(e_fl_name_press(sw, k, fw));
      }
      else {  if (e_hold_until_release("a click on a list row"))
	       fw->nf = e_mouse.y - fw->ya + fw->ia;
	      return(0);  }
   }
   else return(MBKEY);
}

/* scrollbar fluid-drag helpers: every display, through the hold owner */
/**
 * e_scroll_pos_for_thumb_place - The least move of the view that puts the
 * thumb where the pointer is.
 * @px: where the thumb's start should be, in the track's units;
 * @track_start: the track's first unit; @span: how far the thumb's start can
 * go (the track's length less the thumb's);
 * @range: how far the view can go (the text's size less what shows);
 * @old_pos: where the view is now.
 *
 * What the user sees: the view stays put while the pointer moves inside the
 * place the thumb is drawn at (a few pixels, or one cell of the terminal's
 * track), and when the thumb has to change place the view moves only as far
 * as that place needs, so the thumb is under the pointer on every display,
 * going up as well as down.  The thumb at the end of its span shows the last
 * page.
 *
 * The painter floors the thumb's start (wpe_thumb_geometry), so a place is
 * drawn for a run of positions: the thumb is placed at the largest start not
 * past the pointer, and the view is the position of that run nearest to
 * @old_pos.
 */
static int e_scroll_pos_for_thumb_place(int px, int track_start, int span,
                                        int range, int old_pos)
{
 long long last, first;
 int place, pos;

 if (span <= 0 || range <= 0) return 0;
 if (px < track_start) px = track_start;
 if (px > track_start + span) px = track_start + span;
 last = ((long long)(px - track_start + 1) * range + span - 1) / span - 1;
 if (last > range) last = range;
 place = (int)(last * span / range);
 first = ((long long)place * range + span - 1) / span;
 pos = old_pos;
 if (pos < first) pos = (int)first;
 if (pos > last) pos = (int)last;
 if (pos < 0) pos = 0;
 if (pos > range) pos = range;
 return pos;
}

/* The axis a drag moves along. */
#define E_SCROLL_AXIS_H 0
#define E_SCROLL_AXIS_V 1

/* The thumb's track, in window pixels, the text's size and the part of it
   that shows, as the drag of one window keeps them: what a resize changes. */
typedef struct
{
 FENSTER *f;
 int axis;       /* E_SCROLL_AXIS_H or E_SCROLL_AXIS_V */
 int track_a;    /* the track's first unit (pixel, or cell on the terminal) */
 int track_len;  /* its length in the same units */
 int min_len;    /* the shortest the thumb is drawn */
 int max_len;    /* and the longest: a cell on the terminal */
 int thumb_len;  /* its length now, from the same geometry */
 int total;      /* the text's size along the axis */
 int visible;    /* how much of it the window shows */
 int old_pos;    /* where the view was last put: its top line or column */
 int usable;     /* the track still has a range to drag over */
 int pressed;    /* the press's own step was taken (it moves nothing) */
 int grab;       /* where on the thumb it was taken, from the thumb's
                    start, in the track's units */
} EScrollDrag;

/**
 * e_scroll_h_end - Where the horizontal track ends, in the track's units.
 * @f: the window; @unit: the size of a cell in the track's units (pixels on
 * a graphical display, one on the terminal).
 *
 * The graphical bar's track ends at column e.x-3; the terminal's bar has its
 * last thumb cell there and its right arrow at e.x-2, so the track of cells
 * ends one cell after that column.
 */
static int e_scroll_h_end(FENSTER *f, int unit)
{
 if (unit == 1)
  return f->e.x - 2;
 return (f->e.x - 3) * unit;
}

/**
 * e_scroll_drag_view_start - Where the thumb's start is for a view position.
 * @d: the drag, its track worked out; @pos: the view's first line or column.
 *
 * The one thumb geometry (the painters', the hit test's) read at @pos, so the
 * place taken on the thumb and the mapping of the pointer agree with what is
 * drawn.
 */
static int e_scroll_drag_view_start(const EScrollDrag *d, int pos)
{
 int start, len;

 wpe_thumb_geometry(d->track_a, d->track_len, d->total, d->visible, pos,
                    d->min_len, d->max_len, &start, &len);
 return start;
}

/**
 * e_scroll_drag_track - Work out the track of the window dragged, now.
 * @d: the drag; its window and axis are set.
 *
 * Done before the drag and again after every resize, so the thumb goes on
 * following the pointer on the track the window has now.  When the window
 * has no range left (too small, or all of the text shows) the drag is
 * marked unusable and ends.
 */
static void e_scroll_drag_track(EScrollDrag *d)
{
 FENSTER *f = d->f;
 int cell_w, cell_h;
 int start, len;

 e_hold_cell_pixels(&cell_w, &cell_h);
 if (d->axis == E_SCROLL_AXIS_H)
 {
  d->track_a = (f->a.x + 20) * cell_w;
  d->track_len = e_scroll_h_end(f, cell_w) - d->track_a;
  d->total = e_window_text(f)->mx.x;
  d->visible = f->e.x - f->a.x - 1;
  d->old_pos = e_window_screen(f)->c.x;
 }
 else
 {
  d->track_a = (f->a.y + 2) * cell_h;
  d->track_len = (f->e.y - 1) * cell_h - d->track_a;
  d->total = e_window_text(f)->mxlines;
  d->visible = f->e.y - f->a.y - 1;
  d->old_pos = e_window_screen(f)->c.y;
 }
 if (cell_h == 1)
 {
  d->min_len = WPE_THUMB_CELL;
  d->max_len = WPE_THUMB_CELL;
 }
 else
 {
  d->min_len = WPE_THUMB_MIN_PX;
  d->max_len = d->track_len;
 }
 wpe_thumb_geometry(d->track_a, d->track_len, d->total, d->visible,
                    d->old_pos, d->min_len, d->max_len, &start, &len);
 d->thumb_len = len;
 d->usable = (d->track_len - d->thumb_len >= 1 && d->total > d->visible);
}

/**
 * e_scroll_drag_retrack - The desk was laid out for a new size: the drag
 * takes the new track.
 * @self: the EScrollDrag.
 * Return: non-zero when the window still has a track to drag over.
 */
static int e_scroll_drag_retrack(void *self)
{
 EScrollDrag *d = (EScrollDrag *)self;

 e_scroll_drag_track(d);
 wpe_ui_trace("drag track %d-%d", d->track_a, d->track_a + d->track_len);
 return d->usable;
}

/**
 * e_scroll_drag_take_grab - Note where on the thumb the press was.
 * @d: the drag, its track worked out; @pointer: the pointer along the track,
 * in the track's units.
 *
 * What the user gets: the thumb moves with the pointer from where it was
 * taken, as in every toolkit, and does not jump to put its start under the
 * pointer on the first move.
 */
static void e_scroll_drag_take_grab(EScrollDrag *d, int pointer)
{
 d->grab = pointer - e_scroll_drag_view_start(d, d->old_pos);
}

/**
 * e_scroll_drag_show - Show the view the drag put, on every display.
 * @d: the drag.
 *
 * The graphical bars paint their thumb from the view when the screen is
 * drawn; the terminal's thumb is a cell, moved here with the view.
 */
static void e_scroll_drag_show(EScrollDrag *d)
{
 e_schirm(d->f, 0);
 e_window_thumbs_show(d->f);
 e_cursor_pos_only(d->f);
 e_refresh();
}

/**
 * e_scroll_drag_step - Move the view to where the pointer is on the track.
 * @ctx: the EScrollDrag; @x, @y: the pointer's cell (the track is in pixels,
 * read from the owner).
 *
 * What the user sees: the thumb goes where the pointer is along the track, a
 * pixel at a time, and the view with it.  The press itself moves nothing, so
 * a click on the thumb leaves the view where it is.
 */
static void e_scroll_drag_step(void *ctx, int x, int y)
{
 EScrollDrag *d = (EScrollDrag *)ctx;
 int px, py;
 int pointer;
 int want;
 int pos;

 (void)x;
 (void)y;
 e_hold_pointer_pixels(&px, &py);
 pointer = px;
 if (d->axis == E_SCROLL_AXIS_V)
  pointer = py;
 if (!d->pressed)
 {
  d->pressed = 1;
  e_scroll_drag_take_grab(d, pointer);
  return;
 }
 want = pointer - d->grab;
 pos = e_scroll_pos_for_thumb_place(want, d->track_a,
                                    d->track_len - d->thumb_len,
                                    d->total - d->visible, d->old_pos);
 if (pos == d->old_pos)
  return;
 if (d->axis == E_SCROLL_AXIS_H)
  e_window_screen(d->f)->c.x = pos;
 else
  e_window_screen(d->f)->c.y = pos;
 wpe_ui_trace("drag view top %d", pos);
 e_scroll_drag_show(d);
 d->old_pos = pos;
}

/**
 * e_scroll_drag_run - Follow the pointer with the view until the button is
 * let go.
 * @f: the window; @axis: E_SCROLL_AXIS_H or E_SCROLL_AXIS_V.
 *
 * A window resized meanwhile is laid out at once and the thumb goes on
 * following the pointer on the new track, on X11 and Wayland alike; a window
 * that has no range left after it ends the drag.  A key typed, a request to
 * end the editor and another window on top end it too, where it stands.
 */
static void e_scroll_drag_run(FENSTER *f, int axis)
{
 EScrollDrag d;
 EHoldWhy why;
 int saved_cursor_shown = fk_cursor_shown();

 d.f = f;
 d.axis = axis;
 d.pressed = 0;
 d.grab = 0;
 e_scroll_drag_track(&d);
 if (!d.usable)
  return;
 wpe_scroll_dragging = 1;
 why = e_hold_follow_retracking("a scrollbar drag", E_HOLD_ON_EVENT,
                                e_scroll_drag_step, e_scroll_drag_retrack, &d);
 wpe_scroll_dragging = 0;
 fk_cursor(saved_cursor_shown);
 if (why != E_HOLD_END_TOP && why != E_HOLD_END_LOST)
  e_scroll_drag_end_cursor(f);
}

void e_scroll_drag_h(FENSTER *f)
{
 e_scroll_drag_run(f, E_SCROLL_AXIS_H);
}

static void e_scroll_drag_end_cursor(FENSTER *f)
{
 int vp_left = e_window_screen(f)->c.x;
 int vp_right = vp_left + (f->e.x - f->a.x - 2);
 int vp_top = e_window_screen(f)->c.y;
 int vp_bottom = vp_top + (f->e.y - f->a.y - 2);
 int col = e_cursor_display_col(f);
 int row = e_window_text(f)->b.y;

 /* The viewport is counted in screen columns, so the cursor is compared by
    the column it is shown in, not by its byte. */
 if (col < vp_left || col > vp_right)
  col = vp_left;
 if (row < vp_top || row > vp_bottom)
  row = (vp_top + vp_bottom) / 2;
 e_buffer_cursor_set_col(e_window_text(f), row, col);

 e_cursor_pos_only(f);
 e_schirm(f, 1);
 e_refresh();
}

void e_scroll_drag_v(FENSTER *f)
{
 e_scroll_drag_run(f, E_SCROLL_AXIS_V);
}

/* What the trace calls the wait of a click on a scrollbar track. */
#define E_LST_TRACK_CLICK "a click on a scrollbar track"

/* A scrollbar thumb of a list being dragged, in cells. */
typedef struct
{
 int x, y;         /* the bar's first cell */
 int n;            /* the bar's length, arrows included */
 int sw;           /* 0: a vertical bar, 1: a horizontal one */
 int frb;          /* the colour the bar is drawn in */
 int iold, inew;   /* the thumb's cell, before and after the step */
} ELstThumb;

/* The cell of the thumb for a pointer at (@x, @y): along the bar, off its arrows. */
static int e_lst_thumb_cell(const ELstThumb *t, int x, int y)
{
 int first = t->sw == 0 ? t->y : t->x;
 int cell = t->sw == 0 ? y : x;

 if (cell < first + 1)
  cell = first + 1;
 if (cell > first + t->n - 2)
  cell = first + t->n - 2;
 return cell;
}

/* Draw the thumb's mark at @cell: the active or the idle one. */
static void e_lst_thumb_mark(const ELstThumb *t, int cell, int mark)
{
 if (t->sw == 0)
  e_pr_char(t->x, cell, mark, t->frb);
 else
  e_pr_char(cell, t->y, mark, t->frb);
}

/**
 * e_lst_thumb_step - One step of a list's scrollbar thumb dragged with the button down.
 * @ctx: the thumb; @x, @y: the pointer's cell.
 *
 * What the user sees: the thumb goes to the pointer's place along the bar,
 * and is drawn again only when it reached a new cell.
 */
static void e_lst_thumb_step(void *ctx, int x, int y)
{
 ELstThumb *t = (ELstThumb *)ctx;

 t->inew = e_lst_thumb_cell(t, x, y);
 if (t->iold == t->inew)
  return;
 e_lst_thumb_mark(t, t->iold, MCI);
 e_lst_thumb_mark(t, t->inew, MCA);
#ifdef NEWSTYLE
 if (t->sw == 0)
 {
  e_make_xrect(t->x, t->y+1, t->x, t->y+t->n-2, 0);
  e_make_xrect_abs(t->x, t->inew, t->x, t->inew, 1);
 }
 else
 {
  e_make_xrect(t->x+1, t->y, t->x+t->n-2, t->y, 0);
  e_make_xrect_abs(t->inew, t->y, t->inew, t->y, 1);
 }
#endif
 e_refresh();
 t->iold = t->inew;
}

/**
 * e_lst_thumb_drag - Drag a list's scrollbar thumb and say where the list goes.
 * @x, @y, @n, @sw: the bar (see e_lst_mouse); @max: how many entries the list has.
 * @d: entries per cell of the bar; @nf: the entry the list is on now.
 *
 * What the user gets: the thumb follows the pointer while the button is
 * down and the list is on the entry that place stands for when it is let
 * go.  A key typed, a new size or another window on top ends the drag and
 * the list stays where it was.
 * Return: the entry the list goes to.
 */
static int e_lst_thumb_drag(int x, int y, int n, int sw, int max, double d, int nf)
{
 extern struct mouse e_mouse;
 ELstThumb t;
 EHoldWhy why;
 int cell;

 t.x = x;
 t.y = y;
 t.n = n;
 t.sw = sw;
 t.frb = e_gt_col(x, y);
 t.iold = (sw == 0) ? e_mouse.y : e_mouse.x;
 t.inew = t.iold;
#ifdef NEWSTYLE
 if (sw == 0)
  e_make_xrect_abs(x, t.iold, x, t.iold, 1);
 else
  e_make_xrect_abs(t.iold, y, t.iold, y, 1);
 e_refresh();
#endif
 why = e_hold_follow("a list's scrollbar thumb", E_HOLD_ON_EVENT, e_lst_thumb_step, &t);
 if (e_hold_why_is_desk_change(why))
  return nf;
 e_lst_thumb_mark(&t, t.inew, MCI);
 if (why != E_HOLD_END_RELEASE)
  return nf;
 cell = t.inew - ((sw == 0) ? y : x);
 if (cell < 2)
  return 0;
 if (cell > n - 3)
  return max - 1;
 return (int)((cell - 0.5) * d);
}

/*   mouse slider bar control */
int e_lst_mouse(x, y, n, sw, max, nf)
     int x;
     int y;
     int n;
     int sw;
     int max;
     int nf;
{
   extern struct mouse e_mouse;
   int nret;
   double d;
   if(n < 2) return(nf);
   d = ((double)max)/((double)(n-2));
   if(sw == 0)
   {  if(e_mouse.x != x) return(nf);
      if(e_mouse.y < y || e_mouse.y >= y+n) return(nf);
      if(e_mouse.y == y) nret= (nf < 1) ? nf : nf-1;
      else if(e_mouse.y == y+n-1) nret= (nf >= max-1) ? nf : nf+1;
      else
      {  nret = (int) ((e_mouse.y-y-1)*d);
	 if(e_gt_char(e_mouse.x, e_mouse.y) == MCA)
	 {  nret = e_lst_thumb_drag(x, y, n, 0, max, d, nf);
	 }
	 else if(nf < nret)
	 {  nret = (nf+n > max) ? max : nf+n-1;
	    if (!e_hold_until_release(E_LST_TRACK_CLICK)) nret = nf;
	 }
	 else
	 {  nret = (nf-n < 0) ? 0 : nf-n+1;
	    if (!e_hold_until_release(E_LST_TRACK_CLICK)) nret = nf;
	 }
      }
   }
   else
   {  if(e_mouse.y != y) return(nf);
      if(e_mouse.x < x || e_mouse.x >= x+n) return(nf);
      if(e_mouse.x == x) nret= (nf < 1) ? nf : nf-1;
      else if(e_mouse.x == x+n-1) nret= (nf >= max-1) ? nf : nf+1;
      else
      {  nret = (int) ((e_mouse.x-x-1)*d);
	 if( e_gt_char(e_mouse.x, e_mouse.y) == MCA )
	 {  nret = e_lst_thumb_drag(x, y, n, 1, max, d, nf);
	 }
	 else if(nf < nret)
	 {  nret = (nf+n > max) ? max : nf+n-1;
	    if (!e_hold_until_release(E_LST_TRACK_CLICK)) nret = nf;
	 }
	 else
	 {  nret = (nf-n < 0) ? 0 : nf-n+1;
	    if (!e_hold_until_release(E_LST_TRACK_CLICK)) nret = nf;
	 }
      }
   }
   return(nret);
}

/*   mouse window resizer control */

/* A window being moved by its title or resized by a corner. */
typedef struct
{
 FENSTER *f;
 int sw;           /* 0: moved by the title; 1 to 4: resized by the corner, top-left clockwise */
 int xa;           /* how far the pointer was right of the window's left edge at the press */
 int xold, yold;   /* the cell the window was last placed for */
 int xmin, ymin;   /* the smallest the window may become */
 POINT start_a, start_e; /* the window's corners at the press */
 int moved;        /* the window stands elsewhere than at the press */
} EWinDrag;

/**
 * e_eck_window_moved - Does the dragged window stand elsewhere than at the press?
 * @d: the drag.
 *
 * What the user gets: a window the drag moved or resized is no longer shown
 * as maximized, and one the drag brought back to where it was keeps its state.
 * Return: non-zero when a corner differs from the press.
 */
static int e_eck_window_moved(const EWinDrag *d)
{
 const FENSTER *f = d->f;

 return d->start_a.x != f->a.x || d->start_a.y != f->a.y
        || d->start_e.x != f->e.x || d->start_e.y != f->e.y;
}

/**
 * e_eck_limit - Where a drag to (x, y) may put the edges it moves.
 * @d: the drag; @x, @y: the pointer's cell, changed to the edges' place.
 *
 * A moved window stays on the desk and a corner never lets the window shrink
 * below its minimum, as far as the desk has room for it: where the minimum
 * would reach past the desk's edge the window is cut there.  No edge leaves
 * the desk, so the status row stays free and the user keeps the title and the
 * corners to drag the window again.
 */
static void e_eck_limit(const EWinDrag *d, int *x, int *y)
{
 const FENSTER *f = d->f;

 if (d->sw == 0)
 {
  *x -= d->xa;
  if (*x + NUM_COLS_ON_SCREEN > MAXSCOL-1)
   *x = MAXSCOL - f->e.x + f->a.x - 1;
  if (f->e.y + *y - f->a.y > MAXSLNS-2)
   *y = MAXSLNS - f->e.y + f->a.y - 2;
 }
 else if (d->sw == 1)
 {
  if (*x > f->e.x - d->xmin)
   *x = f->e.x - d->xmin;
  if (*y > f->e.y - d->ymin)
   *y = f->e.y - d->ymin;
 }
 else if (d->sw == 2)
 {
  if (*x < f->a.x + d->xmin)
   *x = f->a.x + d->xmin;
  if (*y > f->e.y - d->ymin)
   *y = f->e.y - d->ymin;
 }
 else if (d->sw == 3)
 {
  if (*x < f->a.x + d->xmin)
   *x = f->a.x + d->xmin;
  if (*y < f->a.y + d->ymin)
   *y = f->a.y + d->ymin;
 }
 else if (d->sw == 4)
 {
  if (*x > f->e.x - d->xmin)
   *x = f->e.x - d->xmin;
  if (*y < f->a.y + d->ymin)
   *y = f->a.y + d->ymin;
 }
 if (*x > MAXSCOL-1)
  *x = MAXSCOL-1;
 if (*y > MAXSLNS-2)
  *y = MAXSLNS-2;
 if (*x < 0)
  *x = 0;
 if (*y < 1)
  *y = 1;
}

/**
 * e_eck_place - Put the window's edges where a drag to (x, y) takes them.
 * @d: the drag; @x, @y: the pointer's cell, already inside the desk.
 *
 * A moved window keeps its size; a corner moves the two edges it joins.
 */
static void e_eck_place(EWinDrag *d, int x, int y)
{
 FENSTER *f = d->f;

 e_eck_limit(d, &x, &y);
 if (d->sw == 0)
 {
  f->e.x = NUM_COLS_ON_SCREEN + x;
  f->a.x = x;
  f->e.y = f->e.y + y - f->a.y;
  f->a.y = y;
 }
 else if (d->sw == 1)
 {
  f->a.x = x;
  f->a.y = y;
 }
 else if (d->sw == 2)
 {
  f->e.x = x;
  f->a.y = y;
 }
 else if (d->sw == 3)
 {
  f->e.x = x;
  f->e.y = y;
 }
 else if (d->sw == 4)
 {
  f->a.x = x;
  f->e.y = y;
 }
}

/**
 * e_eck_step - One step of a window dragged by its title or a corner.
 * @ctx: the drag; @x, @y: the pointer's cell.
 *
 * What the user sees: the window follows the pointer, kept on the desk, and
 * is drawn again only when the pointer reached a new cell.
 */
static void e_eck_step(void *ctx, int x, int y)
{
 EWinDrag *d = (EWinDrag *)ctx;
 FENSTER *f = d->f;

 if (y < 1)
  y = 1;
 else if (y > MAXSLNS-2)
  y = MAXSLNS-2;
 if (x < 0)
  x = 0;
 else if (x > MAXSCOL-1)
  x = MAXSCOL-1;
 if (d->xold == x && d->yold == y)
  return;
 d->xold = x;
 d->yold = y;
 e_eck_place(d, x, y);
 d->moved = e_eck_window_moved(d);
 if (f->dtmd == DTMD_FILEDROPDOWN)
 {
  FLWND *fw = e_window_list(f);
  fw->xa = f->a.x+1;
  fw->xe = f->e.x;
  fw->ya = f->a.y+1;
  fw->ye = f->e.y;
 }
 e_move_window_recompose(f);
}

/**
 * e_eck_mouse - Move a window by its title or resize it by a corner.
 * @f: the window; @sw: 0 for the title, 1 to 4 for the corner pressed.
 *
 * What the user gets: the window follows the pointer for as long as the
 * button is down, and the editor sleeps meanwhile and serves a request to
 * end it.  A key typed ends the drag with the window where it stands; a new
 * size or another window on top ends it and leaves the desk to be drawn
 * again.  A window that changed size is no longer maximized.
 */
void e_eck_mouse(FENSTER *f, int sw)
{
 extern struct mouse e_mouse;
 EWinDrag d;
 EHoldWhy why;

 e_ed_rahmen(f, 0);
 d.start_a = f->a;
 d.start_e = f->e;
 d.moved = 0;
 d.f = f;
 d.sw = sw;
 d.xold = e_mouse.x;
 d.yold = e_mouse.y;
 d.xa = d.xold - f->a.x;
 d.xmin = 26;
 d.ymin = 3;
 if (f->dtmd == DTMD_FILEDROPDOWN)
  d.xmin = 15;
 else if (!DTMD_ISTEXT(f->dtmd))
  d.ymin = 9;
 e_click_drag(1);
 why = e_hold_follow("a window dragged by its title or corner", E_HOLD_ON_EVENT,
                     e_eck_step, &d);
 e_click_drag(0);
 if (d.moved)
 {
  f->zoom = 0;
  e_window_placed_by_user(f);
 }
 if (e_hold_why_is_desk_change(why))
  return;
 e_ed_rahmen(f, 1);
 e_refresh();              /* where the window stands now is noted here, once */
}

/**
 * e_arrow_step_line - Move the cursor of a window one line.
 * @f: the window; @delta: -1 for the line above, 1 for the line below.
 *
 * One step of the vertical scrollbar's arrow buttons: the cursor keeps its
 * column, the view follows it and the window is drawn again.  A cursor that
 * is already on the first or the last line stays and draws nothing, so an
 * arrow held at the end of the text costs no screen work.
 */
static void e_arrow_step_line(FENSTER *f, int delta)
{
 int line = e_window_text(f)->b.y;

 e_buffer_cursor_set_col(e_window_text(f), line + delta, e_window_text(f)->clsv);
 if (e_window_text(f)->b.y == line)
  return;
 e_cursor(f, 1);
 e_refresh();
}

/**
 * e_arrow_step_char - Move the cursor of a window one character.
 * @f: the window; @delta: -1 for the character before, 1 for the next.
 *
 * One step of the horizontal scrollbar's arrow buttons: the view follows the
 * cursor and the window is drawn again.  A cursor at the start or the end of
 * the text stays and draws nothing.
 */
static void e_arrow_step_char(FENSTER *f, int delta)
{
 int line = e_window_text(f)->b.y;
 int col = e_window_text(f)->b.x;

 e_buffer_cursor_step(e_window_text(f), delta);
 if (e_window_text(f)->b.y == line && e_window_text(f)->b.x == col)
  return;
 e_cursor(f, 1);
 e_refresh();
}

/**
 * e_arrow_step - Move the cursor one step for a scrollbar arrow.
 * @f: the window; @by_line: non-zero for a line, zero for a character;
 * @delta: -1 towards the start, 1 towards the end.
 *
 * One click on an arrow is one call: the user sees one line or one column
 * move, whatever the hold that follows does.
 */
static void e_arrow_step(FENSTER *f, int by_line, int delta)
{
#ifdef WPE_AI
 if (by_line && wpe_ai_pane_bar_moves(f, delta))  /* the pane's caret is in its prompt: the view moves, as with the wheel */
  return;
#endif
 if (by_line)
  e_arrow_step_line(f, delta);
 else
  e_arrow_step_char(f, delta);
}

/**
 * e_arrow_hold_repeat - Repeat an arrow button while it is held down.
 * @f: the window; @by_line: non-zero for the vertical scrollbar's buttons
 * (a line a step), zero for the horizontal one's (a character a step);
 * @delta: -1 for the button at the start of the bar, 1 for the one at the end.
 *
 * What the user gets: a click on an arrow button at the end of a scrollbar
 * moves the cursor exactly one step, even when the button comes up at once.
 * A button held down goes on moving it after a short delay, at the repeat
 * pace, whether the pointer rests or moves.  The editor
 * sleeps in its own loop between the steps (the held-button owner), so a
 * request to end it is served with the button down.  The repeat stops at the
 * release, when the desk is laid out again, when another window comes on top
 * and when the display is lost.
 */
static void e_arrow_hold_repeat(FENSTER *f, int by_line, int delta)
{
 EHold hold;

 e_hold_begin(&hold, "a click on a scrollbar arrow");
 e_arrow_step(f, by_line, delta);
 while (e_hold_next(&hold, E_HOLD_REPEAT))
 {
  if (e_hold_step_is_tick(&hold))
   e_arrow_step(f, by_line, delta);
 }
 e_hold_end(&hold);
}

/**
 * e_window_mouse_part - The part of window @f the pointer is on, as far as a click there only moves in the text.
 * @f: the window.
 *
 * What the user gets: a click in the text, or on a scroll bar, may do its
 * work also while a question waits beside the window; the frame's buttons,
 * which close, resize or open something, are not among them.
 * Return: E_MOUSE_PART_*.
 */
EMousePart e_window_mouse_part(const FENSTER *f)
{
 extern struct mouse e_mouse;
 int x = e_mouse.x, y = e_mouse.y;

 if (x > f->a.x && x < f->e.x && y > f->a.y && y < f->e.y)
  return(E_MOUSE_PART_TEXT);
 if (x == f->e.x && y > f->a.y && y < f->e.y)
  return(E_MOUSE_PART_BAR_V);
 if (y == f->e.y && x >= f->a.x + E_HBAR_FIRST_COL && x <= f->e.x - 2)
  return(E_MOUSE_PART_BAR_H);
 return(E_MOUSE_PART_OTHER);
}

/** e_scroll_bar_v_mouse - A click on the vertical scroll bar: an arrow, the thumb, or the track beside it. */
static void e_scroll_bar_v_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 BUFFER *b = e_window_text(f);

 if (e_mouse.y == f->a.y + 1)
  e_arrow_hold_repeat(f, 1, -1);
 else if (e_mouse.y == f->e.y - 1)
  e_arrow_hold_repeat(f, 1, 1);
 else if (wpe_chrome_hit_vthumb_of(f, e_mouse.x, e_mouse.y) || e_gt_char(e_mouse.x, e_mouse.y) == MCA)
  e_scroll_drag_v(f);
 else
 {
  int line = e_lst_mouse(f->e.x, f->a.y+1, f->e.y-f->a.y-1, 0, b->mxlines, b->b.y);

#ifdef WPE_AI
  if (line < b->b.y && wpe_ai_pane_bar_moves(f, f->a.y + 2 - f->e.y))      /* a page of the talk */
   return;
  if (line > b->b.y && wpe_ai_pane_bar_moves(f, f->e.y - f->a.y - 2))
   return;
#endif
  e_buffer_cursor_set_col(b, line, b->clsv);
  e_cursor(f, 1);
  e_refresh();
 }
}

/** e_scroll_bar_h_mouse - The same on the horizontal scroll bar. */
static void e_scroll_bar_h_mouse(FENSTER *f)
{
 extern struct mouse e_mouse;
 BUFFER *b = e_window_text(f);
 int first = f->a.x + E_HBAR_FIRST_COL;

 if (e_mouse.x == first)
  e_arrow_hold_repeat(f, 0, -1);
 else if (e_mouse.x == f->e.x - 2)
  e_arrow_hold_repeat(f, 0, 1);
 else if (wpe_chrome_hit_hthumb_of(f, e_mouse.x, e_mouse.y) || e_gt_char(e_mouse.x, e_mouse.y) == MCA)
  e_scroll_drag_h(f);
 else
 {
  e_buffer_cursor_set_col(b, b->b.y,
    e_lst_mouse(first, f->e.y, f->e.x-first-1, 1, b->mx.x, NUM_COLS_OFF_SCREEN_LEFT));
  e_cursor(f, 1);
  e_refresh();
 }
}

/**
 * e_scroll_bar_mouse - A click on one of the scroll bars of window @f; anywhere else it does nothing.
 *
 * What the user gets: the view goes where he put it, and the assistant's pane
 * stays there while new lines come, as after the wheel.
 */
void e_scroll_bar_mouse(FENSTER *f)
{
 EMousePart part = e_window_mouse_part(f);

 if (part == E_MOUSE_PART_BAR_V)
  e_scroll_bar_v_mouse(f);
 else if (part == E_MOUSE_PART_BAR_H)
  e_scroll_bar_h_mouse(f);
#ifdef WPE_AI
 if (part == E_MOUSE_PART_BAR_V)
  wpe_ai_pane_scrolled(f);
#endif
}

/*       Mouse edit window control   */
int e_edt_mouse(int c, FENSTER *f)
{
 int i, ret = 0;
 extern struct mouse e_mouse;
 ECNT *cn = f->ed;

 if (e_mouse.y == 0) return(e_m1_mouse());
 else if (e_mouse.y == MAXSLNS-1) return(e_m3_mouse());
 else if (e_mouse.x >= f->a.x && e_mouse.x <= f->e.x &&
   e_mouse.y >= f->a.y && e_mouse.y <= f->e.y)
 {
  if (e_hit_close_button(f))
   ret = CtrlW;     /* close window: CtrlW closes in both CUA and default mode */
  else if (e_hit_maximize_button(f))
   e_ed_zoom(f);
  else if (e_mouse.x == f->a.x && e_mouse.y == f->a.y) e_eck_mouse(f, 1);
  else if (e_mouse.x == f->e.x && e_mouse.y == f->a.y) e_eck_mouse(f, 2);
  else if (e_mouse.x == f->e.x && e_mouse.y == f->e.y) e_eck_mouse(f, 3);
  else if (e_mouse.x == f->a.x && e_mouse.y == f->e.y) e_eck_mouse(f, 4);
  else if (e_mouse.y == f->a.y) e_eck_mouse(f, 0);
  else if (e_mouse.y == f->e.y && e_mouse.x > f->a.x + 4 &&
    e_mouse.x < f->a.x + 14) ret = AltG;
  else if (e_mouse.y == f->e.y && e_mouse.x == f->a.x + E_EOL_LETTER_COL)
   e_window_eol_toggle(f);
  else if (e_mouse.y == f->e.y && e_mouse.x == f->a.x + 15 && !wpe_window_read_only(f))
  {
   if (f->ins & 1) f->ins &= ~1;
   else f->ins |= 1;
   e_pr_filetype(f);
  }
  else if (e_mouse.y == f->e.y && e_mouse.x == f->a.x + 16 && !wpe_window_read_only(f))
  {
   if (f->ins & 2) f->ins &= ~2;
   else f->ins |= 2;
   e_pr_filetype(f);
  }
  else if (e_mouse.x > f->a.x && e_mouse.x < f->e.x &&
    e_mouse.y > f->a.y && e_mouse.y < f->e.y)
  {
   if (c < -1) ret = e_ccp_mouse(c, f);
   else if (f->dtmd == DTMD_HELP && f->ins == 8 &&
     e_window_text(f)->b.y == e_mouse.y-f->a.y+NUM_LINES_OFF_SCREEN_TOP-1 &&
     ((i = e_window_text(f)->b.x) == e_mouse_cursor(e_window_text(f), e_window_screen(f), f)))
    ret = WPE_CR;
   else
#ifdef PROG
#ifdef DEBUGGER
   {
    if (WpeIsProg() && (e_window_pane(f) == WPE_PANE_WATCHES ||
      e_window_pane(f) == WPE_PANE_MESSAGES ||
      e_window_pane(f) == WPE_PANE_STACK))
     ret = e_d_car_mouse(f);
    else
     e_cur_mouse(f);
   }
#else
   {
    if (WpeIsProg() && e_window_pane(f) == WPE_PANE_MESSAGES)
     ret = e_d_car_mouse(f);
    else
     e_cur_mouse(f);
   }
#endif
#else
    e_cur_mouse(f);
#endif
  }
  else
   e_scroll_bar_mouse(f);
 }
 else
 {
  for (i = cn->mxedt; i > 0; i--)
  {
   if (e_mouse.x >= cn->f[i]->a.x && e_mouse.x <= cn->f[i]->e.x &&
     e_mouse.y >= cn->f[i]->a.y && e_mouse.y <= cn->f[i]->e.y)
   {
#ifdef PROG
    if (WpeIsProg())
     e_d_note_messages_focus_click(cn->f[i]);
#endif
    ret = e_window_key(cn, i);
    break;
   }
  }
 }
 if (!e_hold_until_release("a click in a window"))
  return(0);
 return(ret);
}

int e_mouse_cursor(BUFFER *b, SCHIRM *s, FENSTER *f)
{
 extern struct mouse e_mouse;
 int mx = e_mouse.x;

 /* If click lands on a wide-char spacer cell, back up to the wide char */
 if (mx >= 0 && mx < MAXSCOL && e_mouse.y >= 0 && e_mouse.y < MAXSLNS &&
     (e_gt_flags(mx, e_mouse.y) & CELL_WIDE_SPACER) && mx > 0)
  mx--;

 {
  int row = e_mouse.y-f->a.y+s->c.y-1, col = mx-f->a.x+s->c.x-1;
#ifdef WPE_AI
  col -= wpe_ai_pane_row_lead(f, row);   /* the pane's mark is not a column of the text */
  if (col < 0) col = 0;
#endif
  e_buffer_cursor_set_col(b, row, col);
 }
#ifdef WPE_AI
 wpe_ai_input_clicked(f);        /* a click in the assistant's prompt places its caret */
#endif
 return(b->b.x);
}

/**
 * e_click_modifiers - The modifiers held for the click being handled.
 *
 * What the user gets: Shift, Ctrl and Alt mean the same for a click on every
 * display.  A terminal says them with the click's own report and only the bare
 * Linux console has a keyboard state to ask, so both are taken.
 * Return: E_MOUSE_MOD_* bits.
 */
int e_click_modifiers(void)
{
 extern struct mouse e_mouse;

 return(e_mouse.k | bioskey());
}

/*  Copy, Cut and Paste functions    */
int e_ccp_mouse(int c, FENSTER *f)
{
 BUFFER *b = e_window_text(f->ed->f[f->ed->mxedt]);
 SCHIRM *s = e_window_screen(f->ed->f[f->ed->mxedt]);
 int held = e_click_modifiers();

 if (!e_hold_until_release("a click for copy, cut or paste"))
  return(0);
 if (c == -2)
 {
  e_mouse_cursor(b, s, f);
  return((held & E_MOUSE_MOD_ALT) ? AltEin : ShiftEin);
 }
 else if (c == -4)
 {
  if (held & E_MOUSE_MOD_SHIFT)
   return(ShiftDel);
  return((held & E_MOUSE_MOD_ALT) ? AltDel : CEINFG);
 }
 else return(0);
}

/* Is the place (@ay, @ax) at or before the place (@zy, @zx) in the text? */
static int e_mouse_not_after(int ay, int ax, int zy, int zx)
{
 return(ay < zy || (ay == zy && ax <= zx));
}

/**
 * e_mouse_select_line - A second click on a selected word selects the whole
 * line the cursor is on, all the rows it stands on, without its line break.
 */
static void e_mouse_select_line(BUFFER *b)
{
 POINT first, last;

 first.y = wpe_line_first_row(b, b->b.y);
 first.x = 0;
 last.y = wpe_line_last_row(b, b->b.y);
 last.x = wpe_row_len(b, last.y);
 e_buffer_block_set(b, &first, &last);
}

/* Does the cursor stand in a block inside its own line, the word the click
   before selected, on however many rows it is? */
static int e_mouse_on_selected_word(BUFFER *b, const SCHIRM *s)
{
 POINT at = b->b, begin = s->mark_begin, end = s->mark_end;

 if (begin.y < wpe_line_first_row(b, at.y) || end.y > wpe_line_last_row(b, at.y))
  return(0);
 return((begin.y < at.y || (begin.y == at.y && begin.x <= at.x)) &&
        (at.y < end.y || (at.y == end.y && at.x < end.x)));
}

/* The block runs from its end @kept (E_BUFFER_MARK_BEGIN or _END) to the
   cursor, and that end is the anchor a drag goes on from. */
static void e_mouse_block_keeps(BUFFER *b, int kept)
{
 e_buffer_block_between(b, kept, E_BUFFER_POS_CURSOR);
 e_buffer_mark_from(b, E_BUFFER_MARK_ANCHOR, kept);
}

/**
 * e_mouse_extend_block - A Shift click moves the end of the block that the
 * click is on the side of, and keeps the other end as the anchor the drag
 * goes on from.
 * @bs: where the cursor stood before the click.
 *
 * A click after the block moves its end; before the block, its begin; inside
 * it, the end the cursor was nearer to before the click.
 */
static void e_mouse_extend_block(BUFFER *b, SCHIRM *s, const POINT *bs)
{
 if (e_mouse_not_after(s->mark_end.y, s->mark_end.x, b->b.y, b->b.x))
  e_mouse_block_keeps(b, E_BUFFER_MARK_BEGIN);
 else if (e_mouse_not_after(b->b.y, b->b.x, s->mark_begin.y, s->mark_begin.x) ||
          e_mouse_not_after(s->mark_end.y, s->mark_end.x, bs->y, bs->x))
  e_mouse_block_keeps(b, E_BUFFER_MARK_END);
 else
  e_mouse_block_keeps(b, E_BUFFER_MARK_BEGIN);
}

/* What one step of a text selection works on. */
typedef struct
{
 BUFFER *b;
 SCHIRM *s;
 FENSTER *f;
} ESelectFollow;

/**
 * e_selection_step - One step of a text selection dragged with the button down.
 * @ctx: the selection; @x, @y: the cell the pointer is on.
 *
 * What the user sees: the cursor goes to the pointer (and the view scrolls
 * while the pointer rests at the edge of the window) and the selected block
 * follows it.  A step that moves nothing draws nothing, so a pointer held
 * still costs the screen no work.
 */
static void e_selection_step(void *ctx, int x, int y)
{
 ESelectFollow *sel = (ESelectFollow *)ctx;
 BUFFER *b = sel->b;
 POINT bs;

 (void)x;
 (void)y;
 bs.x = b->b.x;  bs.y = b->b.y;
 e_mouse_cursor(b, sel->s, sel->f);
 if (b->b.x == bs.x && b->b.y == bs.y)
  return;
 e_buffer_block_between(b, E_BUFFER_MARK_ANCHOR, E_BUFFER_POS_CURSOR);
 e_cursor(sel->f, 1);
 e_schirm(sel->f, 1);
 e_refresh();
}

/**
 * e_selection_follow - Select text while the button is held, then settle.
 * @b: the text; @s: its screen state; @f: its window.
 *
 * What the user gets: the block grows with the pointer for as long as the
 * button is down, the editor sleeps meanwhile and serves a request to end
 * it, and when the button is let go the block stays and the cursor is shown.
 * A new size or another window on top ends the selection without drawing.
 */
static void e_selection_follow(BUFFER *b, SCHIRM *s, FENSTER *f)
{
 ESelectFollow sel;
 EHoldWhy why;

 sel.b = b;
 sel.s = s;
 sel.f = f;
 why = e_hold_follow("a text selection", E_HOLD_EVENT_OR_TICK, e_selection_step, &sel);
 e_buffer_mark_from(b, E_BUFFER_MARK_ANCHOR, E_BUFFER_POS_CURSOR);
 WpeMouseRestoreShape();
 if (!e_hold_why_is_desk_change(why))
  e_cursor(f, 1);
}

/*       Mouse cursor in edit window control   */
void e_cur_mouse(f)
     FENSTER *f;
{
   BUFFER *b = e_window_text(f->ed->f[f->ed->mxedt]);
   SCHIRM *s = e_window_screen(f->ed->f[f->ed->mxedt]);
   POINT bs;
   bs.x = b->b.x;  bs.y = b->b.y;
   e_mouse_cursor(b, s, f);
   if((e_click_modifiers() & E_MOUSE_MOD_SHIFT) == 0)
   {  if(b->b.x == bs.x && b->b.y == bs.y && f->dtmd != DTMD_HELP)
      {  if(e_mouse_on_selected_word(b, s))
	    e_mouse_select_line(b);
	 else
	    e_select_word_at_cursor(b);
	 e_schirm(f, 1);
      }
      else
	 e_selection_end(f);
      e_buffer_mark_from(b, E_BUFFER_MARK_ANCHOR, E_BUFFER_POS_CURSOR);
   }
   else
      e_mouse_extend_block(b, s, &bs);
   WpeMouseChangeShape(WpeSelectionShape);
   e_selection_follow(b, s, f);
}

/** Width in screen columns of one colour cell of the colour picker. */
#define E_COLOR_CELL_WIDTH 3
/**
 * e_mouse_color_cell_code - The code of a click on a cell of the colour picker.
 * @row: the cell's row in the picker; @column: its column, from the click's
 * screen column in cell widths.
 *
 * What the user gets: a click on a colour picks that colour.  The code is in
 * the key space, in a band no key and no typed letter shares.
 * Return: WPE_COLOR_CELL_FIRST plus the cell's number.
 */
static int e_mouse_color_cell_code(int row, int column)
{
 return(WPE_COLOR_CELL_FIRST + row * WPE_COLOR_CELLS_PER_ROW + column);
}

/**
 * e_mouse_color_entry_code - The code of a click on an entry of the colour list.
 * @entry: the entry's place in the list, from 0.
 *
 * What the user gets: a click on a name in the colour list selects it.  The
 * code is in the key space, in a band of its own.
 * Return: WPE_COLOR_ENTRY_FIRST plus @entry.
 */
static int e_mouse_color_entry_code(int entry)
{
 return(WPE_COLOR_ENTRY_FIRST + entry);
}

int e_opt_ck_mouse(xa, ya, md)
     int xa;
     int ya;
     int md;
{
   extern struct mouse e_mouse;
   if(e_mouse.x < xa-2 || e_mouse.x > xa+25
			|| e_mouse.y < ya-1 || e_mouse.y > ya+18) return(WPE_CR);
   if(e_mouse.x >= xa && e_mouse.x < xa+24
			&& e_mouse.y > ya && e_mouse.y < ya+17)
   return(e_mouse_color_cell_code(e_mouse.y - ya - 1,
                                  (e_mouse.x - xa) / E_COLOR_CELL_WIDTH));
   else
   return(0);
}

int e_opt_cw_mouse(xa, ya, md)
     int xa;
     int ya;
     int md;
{
   extern struct mouse e_mouse;
   if(e_mouse.y == 0 || e_mouse.y == MAXSLNS-1) return(WPE_ESC);
   if(e_mouse.y == 1 && e_mouse.x == 3) return(WPE_ESC);
   if(e_mouse.x >= xa-30 && e_mouse.x <= xa-3
			&& e_mouse.y >= ya && e_mouse.y <= ya+19) return(WPE_CR);
   if(e_mouse.x >= 1 && e_mouse.x <= 33
			&& e_mouse.y >= 2 && e_mouse.y <= 21)
   {  if(md == 1) return(e_opt_bs_mouse_1());
      else if(md == 2) return(e_opt_bs_mouse_2());
      else if(md == 3) return(e_opt_bs_mouse_3());
      else if(md == COLOR_MODE_AI) return(e_opt_bs_mouse_ai());
      else return(e_opt_bs_mouse());
   }
   if(e_mouse.x > xa && e_mouse.x < xa+12
			&& e_mouse.y > ya && e_mouse.y < ya+20)
   return(e_mouse_color_entry_code(e_mouse.y - ya - 1));
   else
   return(0);
}

int e_opt_bs_mouse_1()
{
   extern struct mouse e_mouse;  /*  return = the entry sw's click code  */
   int sw = 0;
   if(e_mouse.y < 2 || e_mouse.y > 21 ||
	   e_mouse.x < 2 || e_mouse.x > 33) return(0);
   else if(e_mouse.y == 2 && e_mouse.x == 6) sw = 1;
   else if(e_mouse.y == 2 && e_mouse.x >= 17 && e_mouse.x <= 28) sw = 3;
   else if(e_mouse.y == 21 && e_mouse.x >= 5 && e_mouse.x <= 10) sw = 1;
   else if(e_mouse.y == 2 || e_mouse.y == 21) sw = 2;
   else if((e_mouse.y == 3 || e_mouse.y == 5)
		&& e_mouse.x >= 18 && e_mouse.x <= 27) sw = 0;
   else if(e_mouse.y == 4 && (e_mouse.x == 18 || e_mouse.x == 27)) sw = 0;
   else if(e_mouse.y == 4 && e_mouse.x == 20) sw = 1;
   else if(e_mouse.y == 4 && e_mouse.x > 18 && e_mouse.x < 27) sw = 2;
   else sw = 4;
   return(e_mouse_color_entry_code(sw));
}

int e_opt_bs_mouse_2()
{
   extern struct mouse e_mouse;  /*  return = the entry sw's click code  */
   int sw = 0;
   if(e_mouse.y < 2 || e_mouse.y > 21 ||
	   e_mouse.x < 1 || e_mouse.x > 32) return(0);
   else if(e_mouse.y == 2 && e_mouse.x == 4) sw = 1;
   else if(e_mouse.y == 2 || e_mouse.y == 21 ||
	   	e_mouse.x == 1 || e_mouse.x == 32) sw = 0;
   else if(e_mouse.y == 4 && e_mouse.x == 5) sw = 3;
   else if(e_mouse.y == 5 && e_mouse.x >= 5 && e_mouse.x <= 24 ) sw = 5;
   else if(e_mouse.y == 7 && e_mouse.x == 5) sw = 3;
   else if(e_mouse.y == 8 && e_mouse.x >= 5 && e_mouse.x <= 24 ) sw = 4;
   else if(e_mouse.y == 10 && e_mouse.x == 5) sw = 3;
   else if(e_mouse.y == 11 && e_mouse.x >= 5 && e_mouse.x <= 20 ) sw = 7;
   else if(e_mouse.y == 12 && e_mouse.x >= 5 && e_mouse.x <= 20 ) sw = 8;
   else if(e_mouse.y == 13 && e_mouse.x >= 5 && e_mouse.x <= 20 ) sw = 6;
   else if(e_mouse.y == 15 && e_mouse.x == 5) sw = 3;
   else if(e_mouse.y == 16 && e_mouse.x >= 5 && e_mouse.x <= 24 ) sw = 11;
   else if(e_mouse.y == 17 && e_mouse.x == 10) sw = 10;
   else if(e_mouse.y == 17 && e_mouse.x >= 5 && e_mouse.x <= 24 ) sw = 9;
   else if(e_mouse.y == 19 && e_mouse.x == 7) sw = 13;
   else if(e_mouse.y == 19 && e_mouse.x >= 6 && e_mouse.x <= 13 ) sw = 12;
   else if(e_mouse.y == 19 && e_mouse.x >= 19 && e_mouse.x <= 26 ) sw = 14;
   else sw = 2;
   return(e_mouse_color_entry_code(sw));
}

int e_opt_bs_mouse_3()
{
   extern struct mouse e_mouse;  /*  return = the entry sw's click code  */
   int sw = 0;
   if(e_mouse.y < 2 || e_mouse.y > 21 ||
	   e_mouse.x < 1 || e_mouse.x > 32) return(0);
   else if(e_mouse.y == 5) sw = 3;
   else if(e_mouse.y == 9) sw = 1;
   else if(e_mouse.y == 11) sw = 2;
   else if(e_mouse.y == 13) sw = 4;
   return(e_mouse_color_entry_code(sw));
}

/**
 * e_opt_bs_mouse_ai - Map a click on the AI pane colour example to its entry.
 *
 * The example shows one line per role at the rows e_pr_ed_beispiel draws
 * them on; clicking the user's, the machinery, the attention or the error
 * line selects that entry, so the mouse works in this section as in the
 * others.  A click elsewhere in the example keeps the selection.
 */
int e_opt_bs_mouse_ai()
{
   extern struct mouse e_mouse;  /*  return = the entry sw's click code  */
   int sw = -1;
   if(e_mouse.y < 2 || e_mouse.y > 21 ||
	   e_mouse.x < 1 || e_mouse.x > 32) return(0);
   else if(e_mouse.y == OPT_AI_EXAMPLE_USER_ROW) sw = 0;
   else if(e_mouse.y == OPT_AI_EXAMPLE_MACHINERY_ROW) sw = 1;
   else if(e_mouse.y == OPT_AI_EXAMPLE_ATTENTION_ROW) sw = 2;
   else if(e_mouse.y == OPT_AI_EXAMPLE_ERROR_ROW) sw = 3;
   if (sw < 0) return(0);
   return(e_mouse_color_entry_code(sw));
}

int e_opt_bs_mouse()
{
   extern struct mouse e_mouse;
   int sw = 0;
   if(e_mouse.y < 2 || e_mouse.y > 21 ||
	   e_mouse.x < 1 || e_mouse.x > 32) return(0);
   else if(e_mouse.y == 2 && (e_mouse.x == 4 || e_mouse.x == 29 )) sw = 1;
   else if(e_mouse.x == 32 && e_mouse.y > 2 && e_mouse.y < 21 ) sw = 5;
   else if(e_mouse.y == 21 && e_mouse.x > 20 && e_mouse.y < 32 ) sw = 5;
   else if(e_mouse.y == 2 || e_mouse.y == 21 ||
	   e_mouse.x == 1 || e_mouse.x == 32) sw = 0;
   else if(e_mouse.y == 6 && e_mouse.x >= 4 && e_mouse.x <= 30 ) sw = 3;
   else if(e_mouse.y == 7 && e_mouse.x >= 14 && e_mouse.x <= 21 ) sw = 4;
   else if(e_mouse.y == 10 && e_mouse.x >= 4 && e_mouse.x <= 16 ) sw = 6;
   else if(e_mouse.y == 11 && e_mouse.x >= 15 && e_mouse.x <= 20 ) sw = 8;
   else if(e_mouse.y == 13 && e_mouse.x >= 4 && e_mouse.x <= 17 ) sw = 7;
   else if(e_mouse.y == 16 && e_mouse.x >= 4 && e_mouse.x <= 25 ) sw = 9;
   else if(e_mouse.y == 17 && e_mouse.x >= 4 && e_mouse.x <= 23 ) sw = 10;
   else sw = 2;
   return(e_mouse_color_entry_code(sw));
}

/** e_on_list_button - Is the pointer on this button of the list window @f? */
static int e_on_list_button(const FENSTER *f, E_ListButton button)
{
   extern struct mouse e_mouse;
   return(e_mouse.y == e_list_button_row(f, button)
	  && e_mouse.x >= f->e.x-9 && e_mouse.x <= f->e.x-3);
}

int e_data_ein_mouse(f)
     FENSTER *f;
{
   extern struct mouse e_mouse;
   FLWND *fw = e_window_list(f);
   WpeListKind kind = e_window_list_kind(f);
   /* Kinds 4 to 7: the rows above the Show button's place, which the Windows
      list does not paint but has always answered as Add and Edit.  Its
      Delete row is the Show button's own row, and Show is asked first, so
      that row opens the window.  A result list's keys then ignore the
      Add and Edit keys, so the two clicks open nothing. */
   int past_results = (kind >= WPE_LISTKIND_PROJECT_FILES);
   ECNT *cn = f->ed;
   int i, c = 0;
   if(e_mouse.y == 0)
      return(e_key_after_release("a click on the menu bar", AltBl, 0));
   else if(e_mouse.y == MAXSLNS-1) return(e_m3_mouse());
   else if(e_mouse.x < f->a.x || e_mouse.x > f->e.x
	   || e_mouse.y < f->a.y || e_mouse.y > f->e.y)
   {  for(i = cn->mxedt; i > 0; i--)
      {  if(e_mouse.x >= cn->f[i]->a.x && e_mouse.x <= cn->f[i]->e.x
	  && e_mouse.y >= cn->f[i]->a.y && e_mouse.y <= cn->f[i]->e.y)
	 return(e_key_after_release("a click on another window",
				    e_window_key(cn, i), 0));
      }
   }
   else if(e_mouse.x == f->a.x+3 && e_mouse.y == f->a.y) c = WPE_ESC;
   else if(e_mouse.x == f->e.x-3 && e_mouse.y == f->a.y) e_ed_zoom(f);
   else if(e_mouse.x == f->a.x && e_mouse.y == f->a.y) e_eck_mouse(f, 1);
   else if(e_mouse.x == f->e.x && e_mouse.y == f->a.y) e_eck_mouse(f, 2);
   else if(e_mouse.x == f->e.x && e_mouse.y == f->e.y) e_eck_mouse(f, 3);
   else if(e_mouse.x == f->a.x && e_mouse.y == f->e.y) e_eck_mouse(f, 4);
   else if(e_mouse.y == f->a.y && e_mouse.x > f->a.x
				&& e_mouse.x < f->e.x) e_eck_mouse(f, 0);
   else if(e_mouse.y >= fw->ya && e_mouse.y <= fw->ye &&
	e_mouse.x >= fw->xa && e_mouse.x <= fw->xe)  c = AltF;
   else if(e_on_list_button(f, E_LIST_BUTTON_SAVE)) c = WPE_ESC;
   else if(wpe_listsel_is_result_kind(kind)
	    && e_on_list_button(f, E_LIST_BUTTON_SHOW)) c = AltS;
   else if(past_results && e_on_list_button(f, E_LIST_BUTTON_ADD)) c = AltA;
   else if(past_results && e_on_list_button(f, E_LIST_BUTTON_EDIT)) c = AltE;
   else if(past_results && e_on_list_button(f, E_LIST_BUTTON_DELETE)) c = AltD;
   else if(kind == WPE_LISTKIND_PROJECT_FILES
	    && e_on_list_button(f, E_LIST_BUTTON_OPTIONS)) c = AltO;
   else c = AltF;
   if (!e_hold_until_release("a click on a list window"))
    return(0);
   return(c);
}

/* Save the dialog's currently drawn image so the drag loop can stamp it at the
   next position -- the visual "the box follows the pointer" feedback.  The
   geometry matches the classic per-backend framing (the X11 frame reserves the
   last column/row).  Each drag step opens a FRESH snapshot and frees it within
   the same step: e_close_view() frees the view, so keeping one snapshot and
   re-stamping it after it was freed is a use-after-free -- that crashed xwpe on
   the second motion of a title-bar drag (and again on release).  Shared with
   the keyboard mover (e_opt_move), which had the identical fault. */
PIC *e_opt_drag_snapshot(W_OPTSTR *o)
{
#ifndef NEWSTYLE
#if !defined(DJGPP)
 if (!WpeIsXwin())
  return e_open_view(o->xa, o->ya, o->xe, o->ye, 0, 2);
#endif
 return e_open_view(o->xa, o->ya, o->xe - 2, o->ye - 1, 0, 2);
#else
 return e_open_view(o->xa, o->ya, o->xe, o->ye, 0, 2);
#endif
}

/* A dialog being moved by its title. */
typedef struct
{
 W_OPTSTR *o;
 int xa;           /* how far the pointer was right of the dialog's left edge at the press */
 int xold, yold;   /* the cell the dialog was last placed for */
} EDialogDrag;

/**
 * e_opt_eck_step - One step of a dialog dragged by its title.
 * @ctx: the drag; @x, @y: the pointer's cell.
 *
 * What the user sees: the dialog follows the pointer, kept on the desk, with
 * what it covered put back where it was.
 */
static void e_opt_eck_step(void *ctx, int x, int y)
{
 EDialogDrag *d = (EDialogDrag *)ctx;
 W_OPTSTR *o = d->o;
 PIC *snap;

 if(y < 1) y = 1;
 else if(y > MAXSLNS-2) y = MAXSLNS-2;
 if(x < 0) x = 0;
 else if(x > MAXSCOL-1) x = MAXSCOL-1;
 if(d->xold == x && d->yold == y)
  return;
 snap = e_opt_drag_snapshot(o);   /* the box as drawn at the OLD spot */
 wpe_paint_flush_hold(1);         /* the step is one picture: the desk without the box is never sent */
 d->xold = x;  d->yold = y;
 x -= d->xa;
 if(x < 0) x = 0;
 else if(x + o->xe - o->xa > MAXSCOL-1)
  x = MAXSCOL - o->xe + o->xa - 1;
 if(o->ye + y - o->ya > MAXSLNS-2)
  y = MAXSLNS - o->ye + o->ya - 2;
 o->xe = o->xe - o->xa + x; o->xa = x;
 o->ye = o->ye + y - o->ya;  o->ya = y;
 o->pic = e_change_pic(o->xa, o->ya, o->xe, o->ye, o->pic, 1, o->frt);
 e_repaint_windows(o->f->ed->f[o->f->ed->mxedt]);   /* what the old place covered is the windows', not a copy of the box */
 e_opt_box_follow(o);
 if(snap != NULL)
 {  snap->a.x = o->xa;  snap->a.y = o->ya;   /* stamp it at the NEW spot */
    snap->e.x = o->xe;  snap->e.y = o->ye;
    e_close_view(snap, 2);                    /* frees snap; never reused */
 }
 wpe_paint_flush_hold(0);
 if(o->pic == NULL)  e_error(e_msg[ERR_LOWMEM], 1, o->f->fb);   /* it waits for a key: the picture is sent first */
}

/**
 * e_opt_eck_mouse - Move a dialog by its title.
 * @o: the dialog.
 *
 * What the user gets: the dialog follows the pointer for as long as the
 * button is down, and the editor sleeps meanwhile and serves a request to
 * end it.  A key typed ends the drag with the dialog where it stands; a new
 * size or another window on top ends it and leaves the desk to be drawn
 * again.
 */
void e_opt_eck_mouse(o)
     W_OPTSTR *o;
{
   extern struct mouse e_mouse;
   EDialogDrag d;
   EHoldWhy why;
   e_std_rahmen(o->xa, o->ya, o->xe, o->ye, o->name, 0, o->frt, o->frs);
   d.o = o;
   d.xold = e_mouse.x;
   d.yold = e_mouse.y;
   d.xa = d.xold - o->xa;
   e_click_drag(1);
   why = e_hold_follow("a dialog dragged by its title", E_HOLD_ON_EVENT,
                       e_opt_eck_step, &d);
   e_click_drag(0);
   if(e_hold_why_is_desk_change(why))
    return;
   e_std_rahmen(o->xa, o->ya, o->xe, o->ye, o->name, 1, o->frt, o->frs);
   e_refresh();            /* where the dialog stands now is noted here, once */
}

/* Button bits of a mouse report, in the one order the dialog engine relies on:
   left, middle, right.  The X11 and Wayland readers return these bits negated
   as the key code (-1, -2, -4); the terminal readers (ncurses, GPM) return -1.
   Every reader publishes the bits in e_mouse.b. */
#define MOUSE_BTN_LEFT   E_MOUSE_BTN_LEFT
#define MOUSE_BTN_MIDDLE E_MOUSE_BTN_MIDDLE
#define MOUSE_BTN_RIGHT  E_MOUSE_BTN_RIGHT

/* The close glyph of a dialog sits this many cells left of its right border
   (e_draw_titlebar_buttons in we_wind.c paints it at xe-2).  It is the ONLY
   cell of the title row that closes the dialog: the rest of the row drags it. */
#define OPT_CLOSE_BOX_FROM_RIGHT 2

/**
 * e_mouse_report_buttons - Which buttons a mouse report from e_getch names.
 * @c: the negative code e_getch returned for the report
 *
 * Lets the dialog engine tell a left click from a wheel step or a middle or
 * right click without knowing which backend produced the report.  A wheel
 * step on the terminal arrives with no button bit set.
 */
static int e_mouse_report_buttons(int c)
{
 extern struct mouse e_mouse;

 (void)c;
 return(e_mouse.b);
}

/**
 * e_opt_pointer_inside - Is the pointer on the dialog, borders included?
 *
 * The left and bottom borders count as outside (a click there does nothing),
 * the title row and the right border as inside, as the frame has always been
 * hit-tested.
 */
static int e_opt_pointer_inside(W_OPTSTR *o)
{
 extern struct mouse e_mouse;

 if (e_mouse.y < o->ya || e_mouse.y >= o->ye)
  return(0);
 if (e_mouse.x <= o->xa || e_mouse.x >= o->xe)
  return(0);
 return(1);
}

static int e_opt_pointer_on_title_row(W_OPTSTR *o)
{
 extern struct mouse e_mouse;

 return(e_mouse.y == o->ya);
}

static int e_opt_pointer_on_close_box(W_OPTSTR *o)
{
 extern struct mouse e_mouse;

 if (!e_opt_pointer_on_title_row(o))
  return(0);
 return(e_mouse.x == o->xe - OPT_CLOSE_BOX_FROM_RIGHT);
}

/**
 * e_mouse_wait_release - Swallow the rest of a press so the next key is clean.
 *
 * What the user gets: a click on a dialog acts when the button comes up, and
 * the editor serves its loop (a terminate request, a build that ended) while
 * it is down.
 * Return: 1 when the button was let go, 0 when another window, a new size or
 * a lost display ended the wait: the click is then not the user's.
 */
static int e_mouse_wait_release(void)
{
 return e_hold_until_release("a click in a dialog");
}

/**
 * e_opt_mouse - Resolve a mouse report inside a dialog into what it asks for.
 * @o: the dialog
 * @c: the negative code e_getch returned for the report
 *
 * Only button 1 does anything in a dialog: a press on the drawn close box
 * closes it like Esc (WPE_ESC), a press elsewhere on the title row drags it,
 * and a press on a widget returns that widget's code so the engine activates
 * it as a click should.  A scroll-wheel step and the middle and right buttons
 * are ignored, so rolling the wheel over "[ ] Enable" no longer toggles it,
 * and a click that lands on nothing returns -1 for "nothing to do".
 */
int e_opt_mouse(W_OPTSTR *o, int c)
{
 extern struct mouse e_mouse;
 int buttons = e_mouse_report_buttons(c);

 if (!e_opt_pointer_inside(o))
 {
  e_mouse_wait_release();
  return(-1);
 }
 if (!(buttons & MOUSE_BTN_LEFT))
 {
  e_mouse_wait_release();
  return(-1);
 }
 if (e_opt_pointer_on_close_box(o))
 {
  if (!e_mouse_wait_release())
   return(-1);
  return(WPE_ESC);
 }
 if (e_opt_pointer_on_title_row(o))
 {
  e_opt_eck_mouse(o);
  return(-1);
 }
 if (!e_mouse_wait_release())
  return(-1);
 c = e_get_opt_sw(0, e_mouse.x, e_mouse.y, o);
 if (c)
  return(c);
 return(-1);
}

#endif

