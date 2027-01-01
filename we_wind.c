/* we_wind.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_buffer.h"
#include "we_lineend.h"
#include "we_rowkey.h"
#include "we_rowread.h"
#include "we_testdump.h"
#include "we_paint.h"
#include "progr.h"
#include "we_pmsg.h"
#include "we_layout.h"
#include "we_testseam.h"
#include "we_startcmd.h"
#include "we_startplan.h"
#include "we_fit.h"
#include "we_endwork.h"
#include "we_far.h"
#include "we_shown.h"
#include "we_render.h"
#include <errno.h>
#include <stdarg.h>
#include <wchar.h>
#include "we_asktext.h"
#ifdef WPE_AI
#include "we_ai.h"
#endif

#define MAXSVSTR 20

int e_make_xr_rahmen(int xa, int ya, int xe, int ye, int sw);
static void e_draw_titlebar_buttons(int xa, int ya, int xe, int frb, int fes);
static void e_draw_window_buttons(FENSTER *f);
static void e_draw_dialog_close_button(FENSTER *f);
static void e_clear_titlebar_buttons(FENSTER *f);
extern void e_lsp_bar_label(FENSTER *f);   /* name the LSP bar after the server (we_debug.c) */

/* >=0: override colour for the title TEXT only (not the border) on the next
   e_std_rahmen call -- used to draw a read-only window's name dimmed.  Reset to
   -1 by the caller right after. */
static int g_rahmen_hdr_frb = -1;

/* Where a frame's title lives in its top row.  The text starts this many
   cells right of the left corner (the padlock or wrench sits at +2 and +3 and
   the blank before the text at +6); the window number stands this many cells
   left of the right corner, the zoom and close buttons start this many. */
#define FRAME_TITLE_FIRST_COL     7
#define FRAME_NUMBER_COLS_FROM_E  7
#define FRAME_BUTTONS_COLS_FROM_E 5
/* A title room narrower than this draws no title at all. */
#define FRAME_TITLE_MIN_ROOM      5
/* e_pr_text: no hot key in the text. */
#define FRAME_TITLE_NO_HOT        (-1)
/* A window's title is its path and the mark after it. */
#define TITLE_PARTS               2

static void e_frame_draw(int xa, int ya, int xe, int ye, const char *name, int sw,
  int frb, int fes, int has_number);

static int e_scale_y(int val, int old_slns, int new_slns)
{
 int old_range = old_slns - 2;
 int new_range = new_slns - 2;
 if (old_range <= 0) return val;
 return 1 + ((val - 1) * new_range + old_range / 2) / old_range;
}

void e_free_all_pics(ECNT *cn)
{
 int i;
 for (i = 0; i <= cn->mxedt; i++)
 {
  FENSTER *fw = cn->f[i];
  if (fw->pic && fw->pic->buf)
  { free((SCREENCELL *)fw->pic->buf); fw->pic->buf = NULL; }
  if (fw->pic)
  { FREE(fw->pic); fw->pic = NULL; }
 }
}

/**
 * e_repaint_windows - Draw the windows again from their text, without forgetting what the terminal shows.
 * @f: a window of the editor.
 *
 * What the user gets: a dialog moved over the windows gives back what it covered, and the terminal is sent
 * only the cells that differ, not the whole screen at each step of the move.
 */
void e_repaint_windows(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;

 for (i = 1; i <= cn->mxedt; i++)
 {
  e_ed_rahmen(cn->f[i], i == cn->mxedt);
  e_schirm(cn->f[i], i == cn->mxedt);
  if (e_window_is_text(cn->f[i]))
   e_window_thumbs_show(cn->f[i]);        /* the frame's bars are drawn again: so are their thumbs */
 }
}

void e_repaint_desk_nopic(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i, sw;
 if (cn->mxedt < 1)
 {
  e_cls(f->fb->df.fb, f->fb->dc);
  e_ini_desk(f->ed);
  e_refresh();
  return;
 }
 ini_repaint(cn);
 e_abs_refr();
 for (i = 1; i <= cn->mxedt; i++)
 {
  sw = (i == cn->mxedt) ? 1 : 0;
  e_ed_rahmen(cn->f[i], sw);
  e_schirm(cn->f[i], sw);
 }
 e_refresh();
}

/**
 * e_window_placed_by_user - Say that the user gave @f its place.
 * @f: a window the user moved or sized, or that Cascade arranged.
 *
 * From then on a resize keeps the window's share of the screen, as it does
 * for every window, instead of putting it back where its kind opens: the
 * user finds the window where they left it.
 */
void e_window_placed_by_user(FENSTER *f)
{
 f->placed_by_user = 1;
}

/**
 * e_window_placed_by_its_kind - Does @fw take its kind's own place on a resize?
 *
 * The File Manager (and Save As, the wastebasket) is centred by its own rule
 * when it opens; scaling its corners on a resize lands it a column or a row
 * away from where that rule puts it, and every box centred on it moves too.
 * Placing it by the same rule after a resize puts the window, and the box
 * over it, where it opens on a screen of that size.  Only while the user
 * has not placed it: a File Manager the user moved or sized keeps its share
 * of the screen like any window.  A zoomed one stays zoomed, filling the
 * screen.
 * Return: 1 when the window is placed by its kind's rule.
 */
static int e_window_placed_by_its_kind(const FENSTER *fw)
{
 return(fw->dtmd == DTMD_FILEMANAGER && !fw->zoom && !fw->placed_by_user);
}

/**
 * e_list_window_keep_whole - Put a scaled list window at its opening place when its share is too small.
 * @fw: a window just scaled to the screen.
 *
 * What the user gets: a list (Windows, Project, Grep) grows with the screen as every window does, and on a
 * small one stands where it opens there, with its title, names and buttons on the screen.  A window that is
 * no list, or placed by the user, is left as it is; a zoomed one fills the screen and so keeps its corners.
 */
static void e_list_window_keep_whole(FENSTER *fw)
{
 POINT a = fw->a, e = fw->e;

 if (fw->dtmd != DTMD_DATA || fw->placed_by_user)
  return;
 e_list_window_geometry(fw);
 if (e.x - a.x >= fw->e.x - fw->a.x && e.y - a.y >= fw->e.y - fw->a.y)
 {
  fw->a = a;
  fw->e = e;
 }
}

/** e_window_settle - What is left to do for a window scaled to a new screen: a list stays whole, a zoomed
    window keeps the corners it now has. */
static void e_window_settle(FENSTER *fw)
{
 e_list_window_keep_whole(fw);
 if (fw->zoom)
 {
  fw->sa = fw->a;
  fw->se = fw->e;
 }
}

void e_relayout_windows(ECNT *cn, int old_scol, int old_slns)
{
 int i;
 /* Snapshot original a.y/e.y so the overlap-resolution pass below can
    distinguish "newly overlapping after min-height expansion" (needs
    pushing) from "intentionally cascaded by the user" (must be left
    alone). */
 int orig_ay[MAXEDT + 1], orig_ey[MAXEDT + 1];
 for (i = 0; i <= cn->mxedt; i++)
 {
  orig_ay[i] = cn->f[i]->a.y;
  orig_ey[i] = cn->f[i]->e.y;
 }
 for (i = 0; i <= cn->mxedt; i++)
 {
  FENSTER *fw = cn->f[i];
  int at_left   = (fw->a.x <= 0);
  int at_top    = (fw->a.y <= 1);
  int at_right  = (fw->e.x >= old_scol - 1);
  int at_bottom = (fw->e.y >= old_slns - 2);

  if (e_window_placed_by_its_kind(fw))
  {
   e_fm_centered_geometry(fw);
   continue;
  }
  fw->a.x = at_left   ? 0          : fw->a.x * MAXSCOL / old_scol;
  fw->e.x = at_right  ? MAXSCOL - 1 : fw->e.x * MAXSCOL / old_scol;
  fw->a.y = at_top    ? 1           : e_scale_y(fw->a.y, old_slns, MAXSLNS);
  fw->e.y = at_bottom ? MAXSLNS - 2 : e_scale_y(fw->e.y, old_slns, MAXSLNS);

  if (fw->e.x >= MAXSCOL) fw->e.x = MAXSCOL - 1;
  if (fw->e.y >= MAXSLNS - 1) fw->e.y = MAXSLNS - 2;
  if (fw->a.y < 1) fw->a.y = 1;
  if (fw->a.x < 0) fw->a.x = 0;
  if (fw->e.y - fw->a.y < 3)
  {
   if (at_top)
    fw->e.y = fw->a.y + 3;
   else
   {
    fw->a.y = fw->e.y - 3;
    if (!at_top && fw->a.y < 2) fw->a.y = 2;
   }
  }
  if (fw->e.x - fw->a.x < 26)
  {
   if (at_left)
    fw->e.x = fw->a.x + 26;
   else
    fw->a.x = fw->e.x - 26;
  }
  if (fw->e.y >= MAXSLNS - 1) fw->e.y = MAXSLNS - 2;
  if (fw->e.x >= MAXSCOL) fw->e.x = MAXSCOL - 1;
  if (fw->a.y < 1) fw->a.y = 1;
  if (fw->a.x < 0) fw->a.x = 0;
  e_window_settle(fw);
 }
 /* Separate stacked top-anchored text editors that ended up overlapping
    only because the minimum-height expansion grew them past their
    neighbours. Two cases must NOT trigger a push:
      - Popup-style windows (FM, Data, dropdowns) are intentionally
        drawn on top of editors.
      - Editors that the user has cascaded on top of another editor
        were already overlapping in the original layout, so the new
        overlap is not a side-effect of expansion. */
 for (i = 0; i <= cn->mxedt; i++)
 {
  FENSTER *fw = cn->f[i];
  int j;
  if (!DTMD_ISTEXT(fw->dtmd)) continue;
  for (j = 0; j <= cn->mxedt; j++)
  {
   FENSTER *other = cn->f[j];
   if (j == i) continue;
   if (!DTMD_ISTEXT(other->dtmd)) continue;
   if (fw->a.y <= 1 && other->a.y > 1 && fw->e.y >= other->a.y)
   {
    int new_ay = fw->e.y + 1;
    /* Skip when the two windows were already overlapping before the
       relayout -- that's a user-chosen cascade, not collateral damage. */
    if (orig_ey[i] >= orig_ay[j]) continue;
    if (new_ay <= other->e.y - 3)
     other->a.y = new_ay;
   }
  }
 }

 /* Proportional scaling drifts the bottom-docked Messages window: a deep
    shrink+grow leaves it a row below the editor, and in a small grid off the
    screen entirely (hidden).  Re-dock it with its own splitter, which recomputes
    the editor/messages split from the current editor extents rather than scaling
    the old (squashed) position -- so the layout recovers no matter how far the
    window was shrunk.  Shared by all three backends. */
 for (i = 1; i <= cn->mxedt; i++)
  if (e_window_pane(cn->f[i]) == WPE_PANE_MESSAGES)
  {
   e_position_messages_window(cn->f[i], cn);
   break;
  }
 for (i = 1; i <= cn->mxedt; i++)
  if (e_window_pane(cn->f[i]) == WPE_PANE_ASSISTANT)
  {
   e_position_ai_window(cn->f[i], cn);
   break;
  }
}

/* The strip's default split row: the lower third for Messages alone, the
   bottom half for the AI pane (a conversation is tall). */
#define STRIP_SPLIT_MESSAGES  (2 * MAXSLNS / 3)
#define STRIP_SPLIT_AI        (MAXSLNS / 2)
/* The editor keeps at least this many rows above the strip ... */
#define STRIP_SPLIT_MIN       4
/* ... and the strip keeps at least this many rows for itself. */
#define STRIP_SPLIT_MAX       (MAXSLNS - 5)
/* At a very small height the two clamps above conflict (MAXSLNS-5 < 4), which
   would put the strip's top (split+1) below its bottom (MAXSLNS-2): an
   inverted, corrupt window that does not recover on a later grow.  Cap the
   split so the strip keeps at least one row (a.y <= e.y). */
#define STRIP_SPLIT_LAST      (MAXSLNS - 3)
/* The strip's last row: the row above the status line. */
#define STRIP_BOTTOM_ROW      (MAXSLNS - 2)

/**
 * e_win_is_bottom_docked - Is this window one of the bottom strip's panes?
 * @f: the window.
 *
 * Messages, Watches and the AI pane dock along the bottom; the file windows
 * are placed, clamped, tiled and cascaded around them.  Every function that
 * must leave them alone asks here, so adding a docked window is one change
 * and the compiler's output and the conversation stay put in every command.
 * Return: 1 for a docked pane, 0 for a file window or any other window.
 */
static int e_win_is_bottom_docked(const FENSTER *f)
{
 if (f == NULL)
  return 0;
 switch (e_window_pane(f))
 {
  case WPE_PANE_MESSAGES:
  case WPE_PANE_WATCHES:
  case WPE_PANE_ASSISTANT:
   return 1;
  default:
   return 0;
 }
}

/**
 * e_strip_split_row - The row the bottom strip starts under.
 * @cn: the desktop.
 * @self: the window being placed; its own extent is not yet meaningful.
 * @default_split: the split used when no file window ends above it.
 *
 * A file window the user made short keeps its height (the strip starts under
 * it); otherwise the default applies.  The clamps keep both the editor and the
 * strip usable at any terminal size, so a shrink never produces an inverted
 * window.
 * Return: the split row; the strip's first row is the one below it.
 */
static int e_strip_split_row(ECNT *cn, const FENSTER *self, int default_split)
{
 int j, lowest_editor = -1, split_y;

 for (j = 1; j <= cn->mxedt; j++)
 {
  if (cn->f[j] == self) continue;
  if (e_win_is_bottom_docked(cn->f[j])) continue;
  if (cn->f[j]->e.y > lowest_editor)
   lowest_editor = cn->f[j]->e.y;
 }

 if (lowest_editor > 0 && lowest_editor <= default_split)
  split_y = lowest_editor;
 else
  split_y = default_split;

 if (split_y > STRIP_SPLIT_MAX)
  split_y = STRIP_SPLIT_MAX;
 if (split_y < STRIP_SPLIT_MIN)
  split_y = STRIP_SPLIT_MIN;
 if (split_y > STRIP_SPLIT_LAST)
  split_y = STRIP_SPLIT_LAST;
 return split_y;
}

/**
 * e_strip_clamp_bottom - Keep a window's lower corner on or above a row.
 * @end: the lower right corner; @split_y: the last row it may take.
 */
static void e_strip_clamp_bottom(POINT *end, int split_y)
{
 if (end->y > split_y)
  end->y = split_y;
}

/**
 * e_strip_clamp_editors - Keep every file window above the strip.
 * @cn: the desktop.
 * @self: the window being placed; it is never clamped.
 * @split_y: the strip's split row.
 *
 * Only file windows are clamped, so the text never hides under the strip.
 * The docked panes are placed by the strip itself and must be skipped exactly
 * as in the split computation: clamping one of them (positioning Watches with
 * Messages open) would collapse it to e.y = split_y with a.y = split_y + 1, an
 * inverted one-row window.  A zoomed window keeps the whole desk the user
 * gave it; the size it returns to when unzoomed is the one kept above the
 * strip, so a line in Messages never shrinks a zoomed file under its frame.
 */
static void e_strip_clamp_editors(ECNT *cn, const FENSTER *self, int split_y)
{
 int j;

 for (j = 1; j <= cn->mxedt; j++)
 {
  if (cn->f[j] == self) continue;
  if (e_win_is_bottom_docked(cn->f[j])) continue;
  if (cn->f[j]->zoom)
   e_strip_clamp_bottom(&cn->f[j]->se, split_y);
  else
   e_strip_clamp_bottom(&cn->f[j]->e, split_y);
 }
}

/**
 * e_strip_find_window - The open window of that name, or NULL.
 * @cn: the desktop.
 * @self: the window being placed; never returned, so a window does not find
 *        itself when it is created under a docked pane's name.
 * @pane: which pane to look for, by the tag the editor gave it when it opened.
 */
static FENSTER *e_strip_find_window(ECNT *cn, const FENSTER *self,
                                    WpePane pane)
{
 int j;

 for (j = 1; j <= cn->mxedt; j++)
 {
  if (cn->f[j] == self) continue;
  if (e_window_pane(cn->f[j]) == pane)
   return cn->f[j];
 }
 return NULL;
}

/* A placement of the pair moved one of its windows, and nobody has painted
   the pair since (e_strip_pair_moved_take). */
static int strip_pair_moved;

/**
 * e_place_strip_full - Give one docked window the whole strip.
 * @f: the window.
 * @split_y: the strip's split row.
 */
static void e_place_strip_full(FENSTER *f, int split_y)
{
 f->a = e_set_pnt(0, split_y + 1);
 f->e = e_set_pnt(MAXSCOL - 1, STRIP_BOTTOM_ROW);
}

/**
 * e_place_strip_pair - Share the strip between Messages and the AI pane.
 * @msg: the Messages window, placed on the left half.
 * @ai: the AI pane, placed on the right half.
 * @split_y: the strip's split row, the same for both.
 *
 * The one geometry for the two windows, whichever of them opened second: a
 * compile started with the chat open never covers the conversation and a chat
 * opened during a build never covers the compiler's output.
 *
 * Moving either of them leaves the other's frame on the screen where it
 * was: the pair is owed a paint of both (e_strip_pair_moved_take), whichever
 * of the two the caller was asked to paint.
 */
static void e_place_strip_pair(FENSTER *msg, FENSTER *ai, int split_y)
{
 int mid = MAXSCOL / 2;
 POINT msg_a = e_set_pnt(0, split_y + 1);
 POINT msg_e = e_set_pnt(mid - 1, STRIP_BOTTOM_ROW);
 POINT ai_a = e_set_pnt(mid, split_y + 1);
 POINT ai_e = e_set_pnt(MAXSCOL - 1, STRIP_BOTTOM_ROW);

 if (msg->a.x != msg_a.x || msg->a.y != msg_a.y || msg->e.x != msg_e.x ||
     msg->e.y != msg_e.y || ai->a.x != ai_a.x || ai->a.y != ai_a.y ||
     ai->e.x != ai_e.x || ai->e.y != ai_e.y)
  strip_pair_moved = 1;
 msg->a = msg_a;
 msg->e = msg_e;
 ai->a = ai_a;
 ai->e = ai_e;
}

/**
 * e_strip_pair_moved_take - Did a placement move Messages or the AI pane
 * since the last time this was asked?  Asking clears it.
 *
 * What the user gets: a line written to Messages while the pane shares the
 * strip paints both frames, so the pane never keeps the corner it had at the
 * width the strip was before it was shared.
 * Return: 1 when a placement moved one of the pair.
 */
int e_strip_pair_moved_take(void)
{
 int moved = strip_pair_moved;

 strip_pair_moved = 0;
 return(moved);
}

/**
 * e_position_messages_window - Dock Messages (or Watches) along the bottom.
 * @msg: the window being placed.  It may still be under construction, so
 *       only its pointer is trusted, never its name or extent.
 * @cn: the desktop.
 *
 * Alone, the window takes the full width under the lower third of the
 * screen, or under a shorter file window, and the file windows are clamped
 * above it so the compiler's output never hides the text being edited.  When
 * the AI pane is open the two share the strip from the pane's split row,
 * Messages on the left and the pane on the right: a compile started with the
 * chat open shows its output without covering the conversation, and the
 * editors are not pushed up further than the pane already did.
 */
void e_position_messages_window(FENSTER *msg, ECNT *cn)
{
 FENSTER *ai = e_strip_find_window(cn, msg, WPE_PANE_ASSISTANT);
 int split_y;

 if (ai)
 {
  split_y = e_strip_split_row(cn, msg, STRIP_SPLIT_AI);
  e_place_strip_pair(msg, ai, split_y);
  /* The pane was drawn at the full width: its save-under holds that strip
     and the next repaint would restore it over Messages.  Drop it, so the
     repaint opens a fresh view at the pane's new rectangle. */
  e_free_view(&ai->pic);
 }
 else
 {
  split_y = e_strip_split_row(cn, msg, STRIP_SPLIT_MESSAGES);
  e_place_strip_full(msg, split_y);
 }
 e_strip_clamp_editors(cn, msg, split_y);
}

/**
 * e_position_ai_window - Dock the AI chat pane along the bottom.
 * @ai: the pane.
 * @cn: the desktop.
 *
 * Like Messages, the pane never overlaps the editor: the editor keeps the
 * top, the conversation reads down the bottom half (a conversation is tall,
 * so it gets the half rather than the Messages third).  When Messages is
 * also open the two share the strip side by side, Messages on the left and
 * the pane on the right, so neither hides the other.
 */
void e_position_ai_window(FENSTER *ai, ECNT *cn)
{
 int split_y = e_strip_split_row(cn, ai, STRIP_SPLIT_AI);
 FENSTER *msg = e_strip_find_window(cn, ai, WPE_PANE_MESSAGES);

 if (msg)
  e_place_strip_pair(msg, ai, split_y);
 else
  e_place_strip_full(ai, split_y);
 e_strip_clamp_editors(cn, ai, split_y);
}

/**
 * e_invalidate_area - Mark a screen rectangle for full repaint.
 * @xa: Left column.
 * @ya: Top row.
 * @xe: Right column.
 * @ye: Bottom row.
 *
 * Invalidates altschirm cells so e_refresh repaints them, clears
 * extbyte border flags so NEWSTYLE XDrawLine segments get removed,
 * and in X11 mode clears the pixel area to remove stale graphics.
 */
void e_invalidate_area(int xa, int ya, int xe, int ye)
{
 int i, j;

 if (xa < 0) xa = 0;
 if (ya < 0) ya = 0;
 if (xe >= MAXSCOL) xe = MAXSCOL - 1;
 if (ye >= MAXSLNS) ye = MAXSLNS - 1;

 for (j = ya; j <= ye; ++j)
  for (i = xa; i <= xe; ++i)
   altschirm[j * MAXSCOL + i].ch = -1;

#if !defined(NO_XWINDOWS) && defined(NEWSTYLE)
 if (WpeIsXwin())
 {
  int had_borders = 0;
  for (j = ya; j <= ye; ++j)
   for (i = xa; i <= xe; ++i)
   {
    if (extbyte[j * MAXSCOL + i]) had_borders = 1;
    extbyte[j * MAXSCOL + i] = 0;
    if (altextbyte) altextbyte[j * MAXSCOL + i] = 0;
   }
  { int cxa = xa > 0 ? xa - 1 : 0;
    int cya = ya > 0 ? ya - 1 : 0;
    int cxe = xe + 1 < MAXSCOL ? xe + 2 : MAXSCOL;
    int cye = ye + 1 < MAXSLNS ? ye + 2 : MAXSLNS;
    for (j = cya; j < cye; ++j)
     for (i = cxa; i < cxe; ++i)
      altschirm[j * MAXSCOL + i].ch = -1;
  }
 }
#endif
}

/**
 * message_unit_bytes - The bytes of the unit at @s, and its cells.
 * @s: the text there; @avail: the bytes left; @cols: receives its cells.
 *
 * The unit and its cells are the shown-form rule's (we_shown.h), the ones
 * e_pr_text draws a message row with, so a row is wrapped where it is drawn
 * and a letter keeps the accent typed after it.
 * Return: the bytes of the unit.
 */
static int message_unit_bytes(const char *s, int avail, int *cols)
{
 WpeShownUnit u = wpe_shown_cluster((const unsigned char *)s, avail);

 *cols = u.cells;
 return u.bytes;
}

/**
 * message_is_blank - Is the byte at @s a blank a message row may break at?
 * Return: 1 for an ASCII blank; a byte of a letter above ASCII is none.
 */
static int message_is_blank(const char *s)
{
 return isspace((unsigned char)*s);
}

/* break string into multiple line to fit into windows.  A row is at most
   0.8 of the screen's cells wide, counted in the cells its characters are
   drawn in, and a break never falls inside a character; *maxLen is the cells
   of the widest row.

   REM: Caller has to free returned vector!!!
*/
char **StringToStringArray(char *str, int *maxLen, int minWidth, int *anzahl)
{
 int i, j, k, anz = 0, mxlen = 0, max = 0.8 * MAXSCOL;
 int cols = 0, gcols, nb, step, row_cells, len = (int)strlen(str);
 char **s = MALLOC(sizeof(char*));

 for (k = 0, i = 0; str[i]; i += step)
 {
  nb = message_unit_bytes(str + i, len - i, &gcols);
  step = nb;
  if (cols + gcols > max || str[i] == '\n')
  {
   j = i-1;
   if (str[i] != '\n')
    for (; j > 0 && !message_is_blank(str + j); j--)
     ;
   step = nb;
   if(j > k)
   {
    i = j;
    step = 1;
   }
   anz++;
   s = REALLOC(s, anz * sizeof(char *));
   s[anz-1] = MALLOC((i - k + step + 1) * sizeof(char));
   for (j = k; j < i + step; j++)
    s[anz-1][j-k] = str[j];
   if (message_is_blank(str + j - 1))
    j--;
   s[anz-1][j-k] = '\0';
   row_cells = wpe_fit_cells(s[anz-1]);
   if (mxlen < row_cells)
    mxlen = row_cells;
   k = i + step;
   cols = 0;
   continue;
  }
  cols += gcols;
 }
 anz++;
 s = REALLOC(s, anz * sizeof(char *));
 s[anz-1] = MALLOC((i - k + 2) * sizeof(char));
 for (j = k; j <= i; j++)
  s[anz-1][j-k] = str[j];
 row_cells = wpe_fit_cells(s[anz-1]) + 1;
 if (mxlen < row_cells)
  mxlen = row_cells;
 if (mxlen < minWidth)
  mxlen = minWidth;

 *maxLen = mxlen;
 *anzahl = anz;

 return (s);
}

/* The rows of a question box that are not text (its frame, the blanks and
   the buttons: six) and the two the screen keeps for the menu bar and the
   status row: the text gets what is left.  A notice nobody asked for wraps
   its words and leaves out their middle by the same rules (e_message_fit_rows). */
#define E_MESSAGE_FRAME_COLS  8   /* the box is its widest row plus 6, and leaves a column each side */
#define E_MESSAGE_FRAME_ROWS  8
#define E_MESSAGE_ELLIPSIS    "..."
/* Fewer lines than this for the words of a cut question and nobody can tell
   what is asked: the box then takes Esc alone. */
#define E_MESSAGE_READABLE_ROWS 3
static int e_message_fit_rows(char **s, int *anz, int reserved);

/* The error box: its frame is the text's width plus E_ERROR_FRAME_COLS
   columns and E_ERROR_FRAME_ROWS rows.  It is centred as a box one column
   narrower and one row lower, as it has been drawn since 1.5.30a. */
#define E_ERROR_MIN_TEXT     20
#define E_ERROR_SIDE_COLS    1      /* the cell more a box needs to keep both borders on the screen */
#define E_ERROR_SHOWN_CELLS_MAX 512 /* the widest a screen can be */
#define E_ERROR_FRAME_COLS   5
#define E_ERROR_FRAME_ROWS   7
#define E_ERROR_CENTRE_COLS  (E_ERROR_FRAME_COLS - 1)
#define E_ERROR_CENTRE_ROWS  6

/* What the error box's draw hook needs. */
typedef struct
{
 char *text;
 char *header;
 int sw;          /* -1 message, 0 error, 1 serious, 2 fatal */
 FARBE *f;
 int unasked;     /* a kept notice shown at the turn: the user did not ask for it */
 char **lines;    /* the words in rows, wrapped by the message box's rule, or NULL for the one row of @text */
 int nlines;      /* how many rows @lines holds (1 when there are none) */
} E_ERROR_BOX;

/**
 * e_error_ok_row - The row, below the top of the box, of its OK button: one blank
 * row under the last row of words.
 * @e: the box's words.
 */
static int e_error_ok_row(const E_ERROR_BOX *e)
{
 return 3 + (e->nlines > 1 ? e->nlines : 1);
}

/* What a box nobody asked for says closes it, one row under its button.  It is true from the first
   moment: Esc closes the box at once, Enter only once the box has been up a second with no key (an
   Enter before that is not taken, and does not reach the text under the box). */
#define E_ERROR_UNASKED_HINT "Esc closes this; Enter, after a second"
/* What the bottom row names under a question box: the keys the box takes (the letters are on its buttons). */
#define E_MESSAGE_ROW_KEYS " Enter Choose  Tab Next  Esc Cancel"
/* The same for a question box that has one button only: Tab has nowhere to go. */
#define E_MESSAGE_OK_ROW_KEYS " Enter Ok  Esc Close"
/* What the bottom row names under an error box: the keys the box takes. */
#define E_ERROR_ASKED_ROW_KEYS   " Enter Ok  Esc Close"
#define E_ERROR_UNASKED_ROW_KEYS " Esc Close  Enter Ok, after a second"

/**
 * e_error_frame - Draw the frame of an error box and keep what it covers.
 * @box: the box, placed by the owner.
 *
 * A fatal error, or a frame that could not be saved for want of memory,
 * is drawn plain: the box that reports a lack of memory must still show.
 * Without a saved background the box clears the screen when it closes.
 */
static void e_error_frame(WpeBox *box)
{
 E_ERROR_BOX *e = box->self;
 int failed = 1;

 if (e->sw < 2)
  failed = (wpe_box_frame(box, e->header, e->f->nr.fb, e->f->nt.fb, e->f->ne.fb) != 0);
 if (failed)
 {
  box->pic = e_open_view(box->at.bx_left, box->at.bx_top, box->at.bx_right,
                         box->at.bx_bottom, 0, 0);
  e_std_rahmen(box->at.bx_left, box->at.bx_top, box->at.bx_right,
               box->at.bx_bottom, e->header, 1, 0, 0);
 }
}

/* The text drawer's "no hot key": the text of an error box lights none. */
#define E_ERROR_NO_HOT (-1)
/* The attribute of the text of a fatal error. */
#define E_ERROR_FATAL_TEXT_COL 112

/**
 * e_error_box_draw - Draw an error box: its frame, its text and its OK.
 * @box: the box, placed by the owner for the screen as it is now.
 *
 * The text is centred by the cells it takes and drawn a character at a time,
 * so a path with accented or wide letters sits inside the frame.
 * Return: WPE_BOX_DRAWN always: a box that cannot save its background is
 * still drawn, because it is the one that reports the lack of memory.
 */
static WpeBoxDrawn e_error_box_draw(WpeBox *box)
{
 E_ERROR_BOX *e = box->self;
 int xa = box->at.bx_left, xe = box->at.bx_right, ya = box->at.bx_top;
 int text_x = (xe + xa - wpe_fit_cells(e->text))/2;
 int ok = ya + e_error_ok_row(e), i;

 e_error_frame(box);
 if (e->sw < 2)
 {
  if (e->lines != NULL)
   for (i = 0; i < e->nlines; i++)
    e_pr_text((xe + xa - wpe_fit_cells(e->lines[i]))/2, ya + 2 + i, e->lines[i],
              e->f->nt.fb, 0, E_ERROR_NO_HOT, e->f->nt.fb);
  else
   e_pr_text(text_x, ya + 2, e->text, e->f->nt.fb, 0, E_ERROR_NO_HOT,
             e->f->nt.fb);
  e_pr_str((xe + xa - 4)/2, ok, " OK ", e->f->nz.fb, 1, -1,
    e->f->ns.fb, e->f->nt.fb);
  if (e->unasked && wpe_fit_cells(E_ERROR_UNASKED_HINT) < xe - xa)     /* a box too narrow for it leaves the hint out */
   e_pr_text((xe + xa - wpe_fit_cells(E_ERROR_UNASKED_HINT))/2,
             ok + 1, E_ERROR_UNASKED_HINT, e->f->nt.fb, 0,
             E_ERROR_NO_HOT, e->f->nt.fb);
 }
 else
 {
  e_pr_text(text_x, ya + 2, e->text, E_ERROR_FATAL_TEXT_COL, 0,
            E_ERROR_NO_HOT, E_ERROR_FATAL_TEXT_COL);
  e_pr_str((xe + xa - 4)/2, ya + 4, " OK ", 32, 1, -1, 46, 112);
 }
 return(WPE_BOX_DRAWN);
}

/**
 * e_error_box_init - Give the error box its rule: centred, as a box of the
 * text's width, from the row a six-row box would have.
 * @box: receives the box; @e: its text, header, kind and colours; @len: the
 * width the text takes.
 */
static void e_error_box_init(WpeBox *box, E_ERROR_BOX *e, int len)
{
 memset(box, 0, sizeof *box);
 box->what = "an error box";
 box->self = e;
 box->draw = e_error_box_draw;
 box->place.anchor = WPE_BOX_CENTRED_SCREEN;
 int more_rows = e->nlines > 1 ? e->nlines - 1 : 0;      /* the rows of words past the first */

 box->place.w = len + E_ERROR_FRAME_COLS;
 box->place.h = E_ERROR_FRAME_ROWS + more_rows;
 box->place.centre_w = len + E_ERROR_CENTRE_COLS;
 box->place.centre_h = E_ERROR_CENTRE_ROWS + more_rows;
}

#if  MOUSE
/**
 * e_error_click_answer - What a click on an error box answers.
 * @box: the open box.
 * Return: WPE_CR for OK, WPE_ESC for the close box, else 0.
 */
static int e_error_click_answer(WpeBox *box)
{
 extern struct mouse e_mouse;
 int xa = box->at.bx_left, xe = box->at.bx_right, ya = box->at.bx_top;
 int i = e_er_mouse(xa+3, ya,(xe+xa-4)/2, ya + e_error_ok_row(box->self));

 if (i == 0 && e_mouse.y == ya && e_mouse.x == xe-2)
  i = WPE_ESC;   /* clicked the title-bar [X] close box -> dismiss */
 return(i);
}
#endif

/**
 * e_error_read_answer - Read the key that answers an error box.
 * @box: the open box; @ask: the question the box asks, whose answer is the
 * key that takes it away.
 *
 * The key is read as a question's answer, so one typed before the box was
 * shown does not take the box away before the user has read it.
 * Return: Esc, Return or O to leave; WPE_RESIZE when the screen changed
 * (the owner has drawn the box again); anything else otherwise.
 */
static int e_error_read_answer(WpeBox *box, WpeAsk *ask)
{
 int i;

#if  MOUSE
 if ((i = e_toupper(wpe_paint_ask_key(ask))) == -1)
  i = e_error_click_answer(box);
#else
 i = e_toupper(wpe_paint_ask_key(ask));
#endif
 return(i);
}

/**
 * e_error_notice_click - What a click does to the box nobody asked for.
 * @box: the open box.
 * Return: WPE_CR or WPE_ESC for a click on OK or the close box, WPE_NOTICE_ASIDE
 * for a click off the box (given back whole, with its place, to the text), 0
 * for a click on the box that is no answer.
 */
#if  MOUSE
static int e_error_notice_click(WpeBox *box)
{
 extern struct mouse e_mouse;
 WpeTypedKey k;

 if (e_mouse.x >= box->at.bx_left && e_mouse.x <= box->at.bx_right &&
     e_mouse.y >= box->at.bx_top && e_mouse.y <= box->at.bx_bottom)
  return(e_error_click_answer(box));
 /* The button is still the text's: its drag, its release and the second press
    of a double click are read there. */
 memset(&k, 0, sizeof k);
 k.key = -1;
 k.mouse_x = e_mouse.x;
 k.mouse_y = e_mouse.y;
 k.mouse_k = e_mouse.k;
 k.mouse_b = e_mouse.b;
 k.click_when = e_mouse.when;
 e_click_box_aside();
 wpe_paint_notice_give_back(&k);
 return(WPE_NOTICE_ASIDE);
}
#endif

/**
 * e_error_read_notice - Read the key of a box nobody asked for.
 * @box: the open box.
 *
 * Esc, Enter and a click on OK or the close box close it and are used up.
 * Any other key, and a click off the box, closes it and is given back whole,
 * so it does what it would have done without the box (the owner's rule,
 * wpe_paint_notice_answer).  A paste too: its keys belong to the window under
 * the box, so they are read here and none is passed over.
 * Return: what closes it, WPE_RESIZE for a new size, else 0.
 */
static int e_error_read_notice(WpeBox *box)
{
 int c = wpe_paint_field_getch();

#if  MOUSE
 if (c == -1)
  return(e_error_notice_click(box));
#endif
 return(wpe_paint_notice_answer(c));
}

/* What the status row says when a box closed before it was read: the text,
   which Messages now holds, and how many more went there with it. */
#define E_NOTICE_ASIDE_MORE " (and %d more, in Messages)"

/**
 * e_notice_record - Keep the text of a box that closed unread in Messages.
 * @text: what the box said.
 * @more: how many further notices went the same way.
 *
 * The line goes to the Messages window's record without raising it, and the
 * status row says it until the next message, so an error that a key closed
 * before it was read is still there to read.
 */
static char e_notice_status_line[WPE_PAINT_NOTICE_TEXT + 40];

/**
 * e_notice_status_turn - Say the line of a box that closed unread.
 * @data: unused.
 *
 * Run at the key loop's turn, after the key that closed the box was handled,
 * so that key does not take the line away before it is read.
 */
static void e_notice_status_turn(void *data)
{
 (void)data;
 e_status_say_until_key(WpeEditor->f[WpeEditor->mxedt], e_notice_status_line);
}

static void e_notice_record(const char *text, int more)
{
 FENSTER *f = WpeEditor->f[WpeEditor->mxedt];

 e_d_p_message_behind(text, f);
 if (more > 0)
  WPE_FMT_SHOWN(e_notice_status_line, "%s" E_NOTICE_ASIDE_MORE, text, more);
 else
  WPE_FMT_SHOWN(e_notice_status_line, "%s", text);
 wpe_paint_at_every_turn(e_notice_status_turn, NULL, "the status of a notice");
}

/**
 * e_notice_record_rest - A key closed a box unread: the other notices go to Messages.
 * @text: what the box said.
 *
 * Several notices at once would be a box each in the middle of what the user
 * is doing, so after a key closed one, the rest are recorded, not shown, and
 * the status row counts them.  The next box opens when the user pauses again.
 */
static void e_notice_record_rest(const char *text)
{
 char more[WPE_PAINT_NOTICE_TEXT];
 int kind;

 e_notice_record(text, wpe_paint_notices_kept());
 while (wpe_paint_notice_take(more, sizeof more, &kind))
  e_d_p_message_behind(more, WpeEditor->f[WpeEditor->mxedt]);
}

/**
 * e_error_wait_asked - Wait for the answer to an error box a key asked for.
 * @box: the open box.
 *
 * The box is a question: a key typed before it was shown is not its answer.
 */
static void e_error_wait_asked(WpeBox *box)
{
 WpeAsk ask = WPE_ASK("error box");
 int i;

 do
  i = e_error_read_answer(box, &ask);
 while (i != WPE_ESC && i != WPE_CR && i != 'O');
}

/**
 * e_error_wait_notice - Wait for the close of a box nobody asked for.
 * @box: the open box.
 *
 * A key that is not Esc or Enter closes it and is given back whole.
 * Return: 1 when a key other than Esc and Enter closed it, so its text was
 * not read and goes to Messages once the box is gone.
 */
static int e_error_wait_notice(WpeBox *box)
{
 int i;

 do
  i = e_error_read_notice(box);
 while (i != WPE_ESC && i != WPE_CR && i != WPE_NOTICE_ASIDE);
 return(i == WPE_NOTICE_ASIDE);
}

/**
 * e_notice_flat - The words of a notice as one line: the line breaks become blanks.
 * @out, @n: where they go; @text: the notice.
 *
 * For what is kept apart from the box (the status row, Messages) and for a screen with room for one row.
 */
static void e_notice_flat(char *out, size_t n, const char *text)
{
 size_t i;

 (void)wpe_fmt_shown(out, n, "%s", text);
 for (i = 0; out[i] != '\0'; i++)
  if (out[i] == '\n')
   out[i] = ' ';
}

/**
 * e_notice_head_and_end - Fit one line into @cells cells keeping both its start and its end.
 * @out, @n: where it goes; @text: the line; @cells: the room.
 *
 * What the user gets: where the screen has room for one row only, a sentence that ends in its reason is
 * read to the end; the middle is left out, with the mark.
 */
static void e_notice_head_and_end(char *out, size_t n, const char *text, int cells)
{
 char head[WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX)], tail[WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX)];
 size_t mark = strlen(WPE_FMT_CUT_MARK), skip = 0;

 (void)wpe_fit_start(head, sizeof head, text, cells / 2);
 (void)wpe_fit_end(tail, sizeof tail, text, cells - cells / 2 + (int)mark);
 if (strncmp(tail, WPE_FMT_CUT_MARK, mark) == 0)
  skip = mark;                                   /* the head's mark stands for the cut: the tail's is the same one */
 (void)wpe_fmt_shown(out, n, "%s%s", head, tail + skip);
}

/**
 * e_notice_rows - The words of a notice nobody asked for as the rows of its box.
 * @e: the box, whose lines and nlines receive them; @text: the notice; @len: receives the cells of the
 * widest row; @cut: receives 1 when rows were left out.
 *
 * What the user gets: the notice is wrapped by words, as a message box wraps its text (StringToStringArray),
 * so a sentence that ends in its reason ("... could not be opened: Permission denied") is read whole.  Only
 * when the rows do not fit the screen the middle is left out, by the message box's own rule, and the first
 * rows and the last stay.
 */
static void e_notice_rows(E_ERROR_BOX *e, char *text, int *len, int *cut)
{
 int total, i, room = MAXSLNS - E_MESSAGE_FRAME_ROWS;      /* the screen's rows less the box's frame and its two bars */
 char flat[WPE_PAINT_NOTICE_TEXT];

 e->lines = StringToStringArray(text, len, E_ERROR_MIN_TEXT, &e->nlines);
 total = e->nlines;
 if (room < 1)
  room = 1;
 *cut = total > room;
 if (!*cut)
  return;
 if (room >= E_MESSAGE_READABLE_ROWS)
 {
  (void)e_message_fit_rows(e->lines, &e->nlines, 0);
  return;
 }
 /* One or two rows of words: the message box would keep the start only, and the reason is at the end. */
 if (room == 2)
 {
  for (i = 1; i < total - 1; i++)
   FREE(e->lines[i]);
  e->lines[1] = e->lines[total - 1];
  e->nlines = 2;
  return;
 }
 for (i = 0; i < total; i++)
  FREE(e->lines[i]);
 e_notice_flat(flat, sizeof flat, text);
 e->lines[0] = MALLOC(WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX));
 *len = MAXSCOL - E_ERROR_FRAME_COLS - E_ERROR_SIDE_COLS;
 if (*len > E_ERROR_SHOWN_CELLS_MAX)
  *len = E_ERROR_SHOWN_CELLS_MAX;
 e_notice_head_and_end(e->lines[0], WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX), flat, *len);
 e->nlines = 1;
}

/** e_notice_rows_free - Give back the rows of a notice's box. */
static void e_notice_rows_free(E_ERROR_BOX *e)
{
 int i;

 for (i = 0; e->lines != NULL && i < e->nlines; i++)
  FREE(e->lines[i]);
 FREE(e->lines);
 e->lines = NULL;
}

/**
 * e_error_box_open - Open the error box, and say what keys it takes to the bottom row.
 * @box: the box; @unasked: nobody asked for it (it takes Enter only after its second).
 */
static void e_error_box_open(WpeBox *box, int unasked)
{
 wpe_box_open(box);
 if (unasked)
  wpe_paint_box_keys(E_ERROR_UNASKED_ROW_KEYS);
 else
  wpe_paint_box_keys(E_ERROR_ASKED_ROW_KEYS);
}

/*
      Print error message        */
static int e_error_run(char *text, int sw, FARBE *f, int unasked)
{
 WpeBox box;
 E_ERROR_BOX e;
 char shown[WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX)];
 int len, i, aside = 0, room = MAXSCOL - E_ERROR_FRAME_COLS - E_ERROR_SIDE_COLS;
 char *whole = text;
 char flat[WPE_PAINT_NOTICE_TEXT];
 int cut = 0;

 fk_cursor(0);
 WpeMouseChangeShape(WpeErrorShape);
 /* A line wider than the screen would run over both borders of the box and be
    cut at both ends: it is cut at its end, with the mark, so its start (the
    sentence) is read whole.  A caller that has more to say says it elsewhere. */
 if (room > E_ERROR_SHOWN_CELLS_MAX)
  room = E_ERROR_SHOWN_CELLS_MAX;
 e.lines = NULL;
 e.nlines = 1;
 if (unasked && sw < 2)
 {
  e_notice_rows(&e, text, &len, &cut);
  e_notice_flat(flat, sizeof flat, text);
  whole = flat;                    /* what the status row and Messages keep has no line break in it */
 }
 else
 {
  if (room >= E_ERROR_MIN_TEXT && wpe_fit_cells(text) > room)
  {
   (void)wpe_fit_start(shown, sizeof shown, text, room);
   text = shown;
  }
  if ((len = wpe_fit_cells(text)) < E_ERROR_MIN_TEXT) len = E_ERROR_MIN_TEXT;
 }
 if (unasked && sw < 2 && len < wpe_fit_cells(E_ERROR_UNASKED_HINT))
  len = wpe_fit_cells(E_ERROR_UNASKED_HINT);       /* the box is as wide as its words */
 if (unasked && sw < 2 && len > room)
  len = room;                                      /* but never wider than the screen holds */
 e.text = text;
 e.sw = sw;
 e.f = f;
 e.header = NULL;
 e.unasked = unasked;
 if (sw == -1) e.header = "Message";
 else if (sw == 0) e.header = "Error";
 else if (sw == 1) e.header = "Serious Error";
 else if (sw == 2) e.header = "Fatal Error";

 e_error_box_init(&box, &e, len);
 e_error_box_open(&box, unasked);
 if (unasked)
 {
  wpe_ui_trace("notice box says: %s", E_ERROR_UNASKED_HINT);
  wpe_paint_notice_watch();
  aside = e_error_wait_notice(&box);
  wpe_paint_notice_unwatch();
 }
 else
  e_error_wait_asked(&box);
 WpeMouseRestoreShape();
 if (box.pic != NULL) e_close_view(box.pic, 1);
 else e_cls(0, ' ');
 box.pic = NULL;
 wpe_box_close(&box);
 e_notice_rows_free(&e);
 fk_cursor(1);
 if (aside)
  e_notice_record_rest(whole);                                   /* the whole words, not the part the box had room for */
 else if (unasked && cut)
  e_d_p_message_behind(whole, WpeEditor->f[WpeEditor->mxedt]);   /* Esc or Enter closed a box that left words out: Messages holds them */
 if (sw == 1)
 {
  e_exit_status_force(sw);   /* the save question's answer is done, the status stays the error's */
  e_quit(WpeEditor->f[WpeEditor->mxedt]);
 }
 if (sw > 0) WpeExit(sw);
 return(sw);
}

/**
 * e_error_around - Show an error box for a sentence that names @path: when
 * the line is wider than the screen the folders of @path give way and the
 * words around it stay, so the reason at its end is read.
 * @text: the sentence; @path: the path as it stands in it; @sw, @f: as
 * e_error.
 *
 * What the user gets: "Can't find /very/long/path/file.c" on a narrow
 * screen still ends with the file's name.
 */
int e_error_around(char *text, const char *path, int sw, FARBE *f)
{
 char shown[WPE_FIT_SIZE(E_ERROR_SHOWN_CELLS_MAX)];
 int room = MAXSCOL - E_ERROR_FRAME_COLS - E_ERROR_SIDE_COLS;

 if (room > E_ERROR_SHOWN_CELLS_MAX)
  room = E_ERROR_SHOWN_CELLS_MAX;
 if (room >= E_ERROR_MIN_TEXT && wpe_fit_cells(text) > room)
 {
  (void)wpe_fit_around(shown, sizeof shown, room, text, path);
  text = shown;
 }
 return(e_error(text, sw, f));
}

/* What an error box says it is to the screen's owner, and the least @sw that
   ends the editor (a serious or a fatal error). */
#define E_ERROR_WHAT      "an error box"
#define E_ERROR_END_WHAT  "a serious error"
#define E_ERROR_ENDS      1

/* An error as its caller said it. */
typedef struct
{
 char  *text;
 int    sw;
 FARBE *f;
 int    unasked;   /* a kept notice shown at the turn, not asked for by a key */
} EErrorSay;

/**
 * e_error_box_work - Put the error box up and wait for its answer.
 * @data: the EErrorSay.
 *
 * The box reads keys, so it runs only where the screen's owner lets work that
 * reads keys run (wpe_paint_key_work, wpe_paint_end_work).
 */
static void e_error_box_work(void *data)
{
 EErrorSay *say = (EErrorSay *)data;

 wpe_test_ctx_enter(WPE_TEST_CTX_MESSAGE, NULL);
 e_error_run(say->text, say->sw, say->f, say->unasked);
 wpe_test_ctx_leave();
 e_row_bar_after_box(WpeEditor);      /* the one place a box of a kept notice ends, at the turn and at Alt-X alike */
}

/**
 * e_error_end - A serious or fatal error: the box, the save question, the exit.
 * @say: the error.  Does not return.
 *
 * The end runs now, whatever is running.  A second end that starts while the
 * first still asks goes straight to the emergency save and the exit, with the
 * reason for the user to read after the screen is given back.
 */
static void e_error_end(EErrorSay *say)
{
 e_exit_reason_set(say->text);      /* the first one told is the cause */
 if (wpe_paint_end_work(e_error_box_work, say, E_ERROR_END_WHAT))
  return;
 WpeExit(say->sw);
}

/* e_error_told - e_error and e_error_notice: public entry to the message box (errors and plain "Message" notes,
   e.g. an LSP action's "No references found", shown right after the action while
   the server may still be streaming).  The box runs its own getch loop over a
   box that pushes no window, so it opens only from the user's own key or at
   the key loop's turn (the screen's key gate).  Told by a callback or by a
   paint replay, the text is kept and shown at the turn, as the same box,
   between two keys (a paint the user's own key made is at the key, and its
   box opens at once): the caller gets what it always got, its own @sw, whether the user has
   answered or not, and none reads the user's answer.  A serious or fatal error
   (sw >= 1) never waits for a turn: it ends the editor now, from wherever it is
   told.  The box is opened through the layout owner (wpe_box_open), which lays
   it out again when the screen changes size, and reads its key through the
   screen owner's question reader, so a key typed before it does not dismiss it. */
static int e_error_told(char *text, int sw, FARBE *f, int unasked)
{
 EErrorSay say;

#ifdef UNIX
 /* The editor is ending and writing its .ESV files: nobody can answer the
    box, and its terminal may be gone.  The save reports the failure. */
 if (e_emergency_save_running())
  return(sw);
#endif
 say.text = text;
 say.sw = sw;
 say.f = f;
 say.unasked = unasked;
 if (sw >= E_ERROR_ENDS)
  e_error_end(&say);
 else if (wpe_paint_key_work(e_error_box_work, &say, E_ERROR_WHAT) ==
          WPE_KEY_WORK_REFUSED)
  wpe_paint_notice_keep(text, sw);
 return(sw);
}

/** e_error - an error the user's own key or a caller says (the box above). */
int e_error(char *text, int sw, FARBE *f)
{
 return(e_error_told(text, sw, f, 0));
}

/**
 * e_error_notice - A kept notice shown at the key loop's turn.
 * @text, @sw, @f: as e_error.
 *
 * The user did not ask for this box, and was typing when it opened: only Esc,
 * a click on OK and a first Enter close it, and every other key is kept for
 * the editor after it.  The box says what closes it.
 */
int e_error_notice(char *text, int sw, FARBE *f)
{
 return(e_error_told(text, sw, f, 1));
}

/**
 * e_notice_show_kept - Show a kept notice as the box it was said as.
 * @text: its words; @kind: E_NOTICE_OK_BOX for an Ok box of e_message, else
 * the @sw of the e_error that kept it.
 */
static void e_notice_show_kept(char *text, int kind)
{
 if (kind == E_NOTICE_OK_BOX)
 {
  (void)e_message(0, text, WpeEditor->f[WpeEditor->mxedt]);     /* the user's own key asked for it: the box that wraps, so the reason is read */
  e_row_bar_after_box(WpeEditor);
  return;
 }
 (void)e_error(text, kind, WpeEditor->fb);
}

/**
 * e_notices_show - The user is quitting: show every kept notice as its box.
 *
 * Alt-X typed in the same burst as a notice makes the turn wait for keys, so
 * without this the notice would only be printed on the terminal after the
 * screen is given back, which a graphical editor started from a desktop does
 * not show.  Does nothing when the editor is ending for another reason: the
 * end prints what is left.
 */
void e_notices_show(void)
{
 char text[WPE_PAINT_NOTICE_TEXT];
 int kind, left;

 if (wpe_paint_ending() || !wpe_paint_key_work_may())
  return;
 /* Those kept when the user asked to leave, and the count line after them;
    what a stream of errors keeps adding meanwhile is printed at the end. */
 for (left = wpe_paint_notices_kept() + 1; left > 0; left--)
 {
  if (!wpe_paint_notice_take(text, sizeof text, &kind))
   break;
  e_notice_show_kept(text, kind);
 }
}

/**
 * e_message_fit_rows - Cut the text of a question to the rows the screen has.
 * @s: the text's lines, as StringToStringArray made them; @anz: their count,
 * lowered to what fits.
 *
 * A path or a command of thousands of characters wraps into more lines than
 * the screen has rows, and the box then had no room left for its buttons: the
 * user could only press Esc.  The lines in the middle are left out and a line
 * of "..." stands in their place, so the buttons are always on the screen, the
 * first lines (which file) and the last line (what is asked) are shown.
 * Return: 1 when the screen is so low that the question cannot be read: fewer
 * than E_MESSAGE_READABLE_ROWS lines are left for its words and some are
 * cut (the one line left then ends in "...").  A question whose middle only
 * was cut is still readable and keeps its buttons.
 */
static int e_message_fit_rows(char **s, int *anz, int reserved)
{
 int room = MAXSLNS - E_MESSAGE_FRAME_ROWS - reserved;
 char *cut;
 int i, unreadable;

 if (room < 1)
  room = 1;
 if (*anz <= room)
  return(0);
 unreadable = (room < E_MESSAGE_READABLE_ROWS);
 if (!unreadable)
 {
  /* The middle goes: the first lines name the file, the last line is what is
     asked, and both stay on the screen. */
  int head = room - 2;
  char *last = s[*anz - 1];

  for (i = head; i < *anz - 1; i++)
   FREE(s[i]);
  s[head] = WpeStrdup(E_MESSAGE_ELLIPSIS);
  s[head + 1] = last;
  *anz = room;
  return(0);
 }
 for (i = room; i < *anz; i++)
  FREE(s[i]);
 cut = wpe_fmt_dup("%s%s", s[room - 1], E_MESSAGE_ELLIPSIS);
 if (cut != NULL)
 {
  FREE(s[room - 1]);
  s[room - 1] = cut;
 }
 *anz = room;
 return(unreadable);
}

/**
 * e_say_read_refused - Tell the user a file was not read, and why.
 * @f: a window of the desktop; @what: the noun ("project file"), ASCII;
 * @path: the name that was refused; @o: the owner's outcome.
 *
 * What the user gets: the path and the reason in one sentence ("Cannot open
 * project file /w/p.prj: it is a pipe."), at the path's own length so the
 * reason after a long path is not cut off.  "Not found" is said only for a
 * name that does not exist.  Running out of memory says so the usual way.
 */
void e_say_read_refused(FENSTER *f, const char *what, const char *path, const WpeReadOutcome *o)
{
 char *text = wpe_read_say_dup(what, path, o);

 if (!text)
 {
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return;
 }
 e_message(0, text, f);
 FREE(text);
}

/**
 * e_say_path_refused - Tell the user the system refused a path, and why.
 * @f: a window of the desktop; @what: the noun, ASCII; @path: the name;
 * @err: the errno of the refusal.
 *
 * The same box as e_say_read_refused, for a caller that holds an errno and no
 * outcome: a getcwd, an access, a stat.
 */
void e_say_path_refused(FENSTER *f, const char *what, const char *path, int err)
{
 WpeReadOutcome o;

 wpe_read_outcome_errno(&o, err);
 e_say_read_refused(f, what, path, &o);
}

/* One button of a message box: what it says, the key that presses it (an
   Alt letter, or WPE_ESC for Cancel) and what the box answers for it. */
typedef struct {
 const char *label;
 int key;
 int answer;
} E_MsgButton;

/* A message box's buttons, left to right, and the answer for a key that
   names none of them (a resize, a closed box): the one that does nothing. */
typedef struct {
 const E_MsgButton *button;
 int count;
 int fallback;
 int letters_when_cut;   /* the quit boxes only: the user asked for them, so their
                            letters answer when the question is cut; every other
                            question takes Esc alone */
 int program_asked;      /* a question that may come when the user did not ask for it (a
                            close request, a signal): a key typed before it was seen does
                            not answer it, so the letters of a word typed in the text are
                            not taken for "Quit without saving".  The quit question the
                            user asked for with Alt-X is answered at once all the same
                            (wpe_paint_opens_in_key_turn) */
} E_MsgTable;

/* A check box a message box may carry above its buttons: its words, the key
   that toggles it, and its state (off by default), read back after the box. */
typedef struct {
 const char *label;
 int key;
 int on;
} E_MsgCheck;

/* The columns a check box takes besides its words: its mark and margins. */
#define E_MSG_CHECK_COLS 12

/* The answers the quit box gives, besides the Yes/No/Cancel ones. */
#define E_MSG_SAVE_ALL WPE_ENDWORK_ANSWER_SAVE
#define E_MSG_DROP     WPE_ENDWORK_ANSWER_DROP
#define E_MSG_STAY     WPE_ENDWORK_ANSWER_STAY

static const E_MsgButton e_msg_ok_buttons[] = {
 { "Ok", AltO, 'Y' }
};
static const E_MsgButton e_msg_ask_buttons[] = {
 { "Yes", AltY, 'Y' }, { "No", AltN, 'N' }, { "Cancel", WPE_ESC, WPE_ESC }
};
static const E_MsgButton e_msg_quit_buttons[] = {
 { "Save all and quit", AltS, E_MSG_SAVE_ALL },
 { "Quit without saving", AltQ, E_MSG_DROP },
 { "Cancel", WPE_ESC, E_MSG_STAY }
};
static const E_MsgButton e_msg_quit_only_buttons[] = {
 { "Quit", AltQ, E_MSG_DROP }, { "Cancel", WPE_ESC, E_MSG_STAY }
};
/* The answer that ends the work the assistant does from a window. */
#define E_MSG_END_WORK 'E'
static const E_MsgButton e_msg_end_work_buttons[] = {
 { "End the work", AltE, E_MSG_END_WORK }, { "Cancel", WPE_ESC, WPE_ESC }
};

/* What a question that is cut shows instead of its buttons. */
static const E_MsgButton e_msg_cancel_buttons[] = {
 { "Cancel", WPE_ESC, WPE_ESC }
};

#define E_MSG_TABLE(buttons, fallback) \
 { buttons, (int)(sizeof(buttons) / sizeof((buttons)[0])), fallback, 0, 0 }
#define E_MSG_ASKED_TABLE(buttons, fallback) \
 { buttons, (int)(sizeof(buttons) / sizeof((buttons)[0])), fallback, 0, 1 }
#define E_MSG_QUIT_TABLE(buttons) \
 { buttons, (int)(sizeof(buttons) / sizeof((buttons)[0])), E_MSG_STAY, 1, 1 }
static const E_MsgTable e_msg_ok = E_MSG_TABLE(e_msg_ok_buttons, 'Y');
static const E_MsgTable e_msg_ask = E_MSG_ASKED_TABLE(e_msg_ask_buttons, WPE_ESC);
static const E_MsgTable e_msg_cancel = E_MSG_TABLE(e_msg_cancel_buttons, WPE_ESC);
static const E_MsgTable e_msg_quit = E_MSG_QUIT_TABLE(e_msg_quit_buttons);
static const E_MsgTable e_msg_quit_only = E_MSG_QUIT_TABLE(e_msg_quit_only_buttons);
static const E_MsgTable e_msg_end_work = E_MSG_ASKED_TABLE(e_msg_end_work_buttons, WPE_ESC);

static int e_message_asks_to_scroll(const E_MsgTable *t);
static void e_message_mark_costing(W_OPTSTR *o, const E_MsgTable *t);

/* The columns around a row of buttons: the first starts this far in, the last
   ends this far from the frame, and two buttons leave this gap between. */
#define E_MSG_BUTTONS_LEFT   4
#define E_MSG_BUTTONS_RIGHT  3
#define E_MSG_BUTTONS_GAP    2
#define E_MSG_FRAME_COLS     6    /* the frame and the margins around the text */
#define E_MSG_LONE_PAD       2    /* a lone button sits this much left of centre */

/**
 * e_message_box_refused_by_test - Does a test ask this message box not to draw?
 *
 * Only with the test guard and XWPE_TEST_FAULT=message-not-drawn:N: the Nth
 * message box of the run is not drawn, as when no memory is there for its
 * background, so a row can show what a caller does with a question nobody
 * answered.
 */
static int e_message_box_refused_by_test(void)
{
 static int boxes;
 int nth = wpe_test_fault_count(WPE_TEST_FAULT_MESSAGE_NOT_DRAWN);

 if (nth == 0)
  return(0);
 boxes++;
 return(boxes == nth);
}

/* What e_message_box gives back when there was no box to answer. */
#define E_MESSAGE_NOT_DRAWN (-1)

/**
 * e_message_row_x - The column of one button of a table in one row.
 * @t: the table; @i: the button; @w: the frame's width.
 * Return: the first button at the left, the last at the right, a button
 * between them (or a lone one) in the middle.
 */
static int e_message_row_x(const E_MsgTable *t, int i, int w)
{
 int len = (int)strlen(t->button[i].label);

 if (t->count == 1)
  return((w - len - E_MSG_LONE_PAD) / 2);
 if (i == 0)
  return(E_MSG_BUTTONS_LEFT);
 if (i == t->count - 1)
  return(w - E_MSG_BUTTONS_RIGHT - len);
 return((w - len) / 2);
}

#define E_MESSAGE_ONE_OFF 0
#define E_MESSAGE_SERIES  1

/* A guarded question is wide enough for the line that says how to answer it. */
#define E_MESSAGE_GUARDED_WIDTH 36

/**
 * e_message_box_min_width - How wide a message box is at least.
 * @guarded: whether it is a question the program opened for the user.
 *
 * A guarded question is wide enough for its line, but never wider than the
 * screen with both frames: on a 40-column screen it takes what is left.
 */
static int e_message_box_min_width(int guarded)
{
 int room = MAXSCOL - E_MESSAGE_FRAME_COLS;

 if (!guarded)
  return 22;
 return E_MESSAGE_GUARDED_WIDTH < room ? E_MESSAGE_GUARDED_WIDTH : room;
}

/**
 * e_message_box_guarded - Is this question one the program opened for the user?
 * @sw: 0 for a notice, else a question; @series: E_MESSAGE_SERIES for a row
 * of questions the user answers on purpose.
 * Return: 1 when a Yes/No question opens later than the user's own key.
 *
 * What the user gets: a Yes/No box that comes up after a wait (a reply that
 * came late, a build that ended) takes a plain key, Enter included, only
 * after a second in which he pressed nothing, so text he is typing never
 * answers it.  A box his own key opened at once answers him at once.
 */
static int e_message_box_guarded(int sw, int series)
{
 return sw && series != E_MESSAGE_SERIES && !wpe_paint_opens_in_key_turn();
}

/**
 * e_message_buttons_overlap - Do two buttons of a table touch in a frame of
 * width @w, or come closer than the gap?
 * @t: the table; @w: the frame's width.
 * Return: 1 when they do, else 0.
 */
static int e_message_buttons_overlap(const E_MsgTable *t, int w)
{
 int i, end;

 for (i = 1; i < t->count; i++)
 {
  end = e_message_row_x(t, i - 1, w) + (int)strlen(t->button[i - 1].label);
  if (end + E_MSG_BUTTONS_GAP > e_message_row_x(t, i, w))
   return(1);
 }
 return(0);
}

/**
 * e_message_row_width - The columns a table's buttons need in one row.
 * @t: the table.
 * Return: the room from the frame's left edge to its right.
 */
static int e_message_row_width(const E_MsgTable *t)
{
 int i, w = E_MSG_BUTTONS_LEFT + E_MSG_BUTTONS_RIGHT;

 for (i = 0; i < t->count; i++)
  w += (int)strlen(t->button[i].label) + (i ? E_MSG_BUTTONS_GAP : 0);
 while (e_message_buttons_overlap(t, w))
  w++;
 return(w);
}

/* The columns the screen keeps free beside a message box's frame. */
#define E_MSG_SCREEN_MARGIN 2

/**
 * e_message_stacked - Do the buttons go one under the other?
 * @t: the table.
 * Return: 1 when their row is wider than the screen holds, else 0.
 *
 * What the user gets: at any size the editor runs at every button is drawn
 * and works.  On a screen too narrow for the row they stand one under the
 * other, each centred.
 */
static int e_message_stacked(const E_MsgTable *t)
{
 return(t->count > 1 && e_message_row_width(t) > MAXSCOL - E_MSG_SCREEN_MARGIN);
}

/**
 * e_message_buttons_width - The columns a table's buttons need.
 * @t: the table.
 * Return: the room from the frame's left edge to its right: the row, or the
 * widest button when they are stacked.
 */
static int e_message_buttons_width(const E_MsgTable *t)
{
 int i, widest = 0;

 if (!e_message_stacked(t))
  return(e_message_row_width(t));
 for (i = 0; i < t->count; i++)
  if ((int)strlen(t->button[i].label) > widest)
   widest = (int)strlen(t->button[i].label);
 return(widest + E_MSG_BUTTONS_LEFT + E_MSG_BUTTONS_RIGHT);
}

/**
 * e_message_button_x - The column of one button of a table.
 * @t: the table; @i: the button; @w: the frame's width.
 * Return: its place in the row, or centred when the buttons are stacked.
 */
static int e_message_button_x(const E_MsgTable *t, int i, int w)
{
 if (e_message_stacked(t))
  return((w - (int)strlen(t->button[i].label)) / 2);
 return(e_message_row_x(t, i, w));
}

/**
 * e_message_table_answer - What a message box answers for the key it ended on.
 * @t: the table the box was made from; @ret: the key the box returned.
 * Return: the answer of the button @ret presses, else the table's fallback.
 *
 * The one mapping of every message box, a function of its table: Yes, No and
 * Cancel, Ok and the quit box all answer through it.  A question nobody saw,
 * because no memory was there for its box (@ret E_MESSAGE_NOT_DRAWN), is
 * never a Yes: its fallback is the Cancel every caller of a question already
 * has, so "save?", "overwrite?", "replace?" and "quit without saving?" leave
 * the text, the window and the other file as they are.  A notice (Ok alone)
 * has nothing to cancel and answers 'Y' for anything but Esc, a box not drawn
 * included.
 */
static int e_message_table_answer(const E_MsgTable *t, int ret)
{
 int i;

 for (i = 0; i < t->count; i++)
  if (t->button[i].key == ret)
   return(t->button[i].answer);
 if (ret == WPE_ESC)
  return(WPE_ESC);        /* Esc on a box with no Cancel button */
 return(t->fallback);
}

/**
 * e_message_add_buttons - Put a table's buttons on a box.
 * @o: the box, its frame placed; @t: the table.
 */
static void e_message_add_buttons(W_OPTSTR *o, const E_MsgTable *t)
{
 int i, y, nc, w = o->xe - o->xa, last = o->ye - o->ya - 2;

 for (i = 0; i < t->count; i++)
 {
  y = last;
  if (e_message_stacked(t))
   y = last - (t->count - 1 - i);
  nc = 0;
  if (t->button[i].key == WPE_ESC)
   nc = -1;
  e_add_bttstr(e_message_button_x(t, i, w), y, nc, t->button[i].key,
               (char *)t->button[i].label, NULL, o);
 }
}

/* Words a box makes again for each screen size: its text and the label of its check box are cut for the width
   the screen has, so they cannot be kept as the copy that was cut at the opening. */
typedef struct
{
 void  (*make)(void *ud, char *text, size_t text_size, char *label, size_t label_size);
 void   *ud;
 char   *text;               /* the storage the words are made into */
 size_t  text_size;
 char   *label;              /* ... and the check box's label, which the check box points at */
 size_t  label_size;
} E_MsgWords;

/* What a message box is built from for as long as it is open: what the caller asked for (kept, so each new
   screen size decides again from it), and the table of the layout the screen has now. */
typedef struct
{
 const E_MsgTable *given;    /* the caller's table */
 const E_MsgTable *table;    /* the table of the layout now: the Cancel table when the words are cut */
 const char       *title;
 char             *text;
 int               crsw;     /* the caller's key for Enter */
 E_MsgCheck       *check;
 const E_MsgWords *words;    /* the words made again at each build, or NULL: @text stays as it was given */
} E_MsgBuild;

/**
 * e_message_put_check - Put the check box of a message box on its row, made once.
 * @o: the box; @check: the caller's check box, or NULL; @anz: the rows of words above it.
 *
 * The first build makes the check box; a later one keeps the state the user gave it and moves its row and
 * its words, which follow the width the screen has now.
 */
static void e_message_put_check(W_OPTSTR *o, const E_MsgCheck *check, int anz)
{
 if (check == NULL)
  return;
 if (o->sn == 0)
 {
  e_add_sswstr(E_MSG_BUTTONS_LEFT, 2 + anz, 0, check->key, check->on, (char *)check->label, o);
  return;
 }
 o->sstr[0]->y = 2 + anz;
 FREE(o->sstr[0]->header);
 o->sstr[0]->header = WpeStrdup(check->label);
}

/**
 * e_message_build - Cut the message box's words and put its buttons for the screen as it is.
 * @o: the box; @ud: the E_MsgBuild.
 * Return: 0, or -1 when memory ran out (the box keeps what it had).
 *
 * Run at the opening and by the dialog's owner at every new screen size.  What the user chose stays: the
 * check box is made once and only moved to its row.  When the words no longer fit the box takes no answer
 * but Esc, Enter is never a yes, and when they fit again the buttons are back.
 */
static int e_message_build(W_OPTSTR *o, void *ud)
{
 E_MsgBuild *b = ud;
 const E_MsgTable *t = b->given;
 E_MsgCheck *check = b->check;
 int i, mxlen = 0, anz = 0, rows, below = 0, crsw = b->crsw;
 char **s;

 if (b->words != NULL)               /* cut for the width the screen has now */
 {
  b->words->make(b->words->ud, b->words->text, b->words->text_size, b->words->label, b->words->label_size);
  b->text = b->words->text;
 }
 if (e_message_stacked(t))
  below = t->count - 1;               /* the buttons stand one under the other */
 if (check != NULL)
  below++;                            /* and a check box has its own row */
 s = StringToStringArray(b->text, &mxlen, e_message_box_min_width(o->guarded), &anz);
 if (!s)
  return(-1);
 e_opt_free_static(o);
 e_opt_view_reset(o);                /* the words are made again, at their first places and not yet seen */
 /* A question with a choice keeps every row of its words: the box scrolls, and no yes comes before they
    were read.  The words of the others that are not on the screen take no answer but Esc, and Enter is
    never a yes; the quit boxes keep their letters, because the user asked for them. */
 if (!e_message_asks_to_scroll(t) && e_message_fit_rows(s, &anz, below))
  crsw = WPE_ESC;
 b->table = t;
 o->clipped_answers = t->letters_when_cut;
 if (mxlen + E_MSG_FRAME_COLS < e_message_buttons_width(t))
  mxlen = e_message_buttons_width(t) - E_MSG_FRAME_COLS;
 rows = anz + below;
 if (check != NULL && mxlen < wpe_fit_cells(check->label) + E_MSG_CHECK_COLS)
  mxlen = wpe_fit_cells(check->label) + E_MSG_CHECK_COLS;

 o->ye = MAXSLNS - 6;
 o->ya = o->ye - rows - 5;
 o->xa = (MAXSCOL - mxlen - 6)/2;
 o->xe = o->xa + mxlen + 6;
 o->guard_row = anz + 2;          /* the blank row above the buttons */

 o->bgsw = 0;
 o->name = b->title ? (char *)b->title : "Message";
 for (i = 0; i < anz; i++)
 {
  e_add_txtstr((o->xe-o->xa-wpe_fit_cells(s[i]))/2, 2+i, s[i], o);
  FREE(s[i]);
 }
 FREE(s);
 e_message_put_check(o, check, anz);
 o->crsw = crsw;
 if (crsw != t->button[0].key || check != NULL)
  o->bgsw = crsw;         /* the focus starts there: Enter presses the focused button */
 e_message_add_buttons(o, t);
 e_message_mark_costing(o, t);
 return(0);
}

/**
 * e_message_asks_to_scroll - Is this a question the screen may cut and the user scrolls?
 * @t: the buttons.
 * Return: 1 for a table with a choice that is not a quit box, else 0.
 */
static int e_message_asks_to_scroll(const E_MsgTable *t)
{
 return(t->count > 1 && !t->letters_when_cut);
}

/**
 * e_message_mark_costing - Tell the engine which answers of a question cost something.
 * @o: the box with its buttons; @t: the table.
 *
 * A Yes that approves or overwrites and a No that throws away cannot be taken back; only Cancel, which is
 * Esc, changes nothing.  A question that says nothing has it so on every button but Cancel.
 */
static void e_message_mark_costing(W_OPTSTR *o, const E_MsgTable *t)
{
 int i;

 if (!e_message_asks_to_scroll(t))
  return;
 for (i = 0; i < t->count; i++)
  if (t->button[i].key != WPE_ESC)
   e_opt_button_costs(o, t->button[i].key);
}

/**
 * e_message_run - Run the box @o of a table, with the bottom row naming the keys it takes.
 * @o: the box; @t: its buttons; @check: its check box, or NULL; @series: as e_message_box.
 *
 * What the user gets: under the box the row names Tab only when there is a second place to go to.  Words
 * said for a box that was not drawn are forgotten, so no later box gets them.
 * Return: what the box's reader answered.
 */
static int e_message_run(W_OPTSTR *o, const E_MsgTable *t, const E_MsgCheck *check, int series)
{
 int ret;

 if (t->count > 1 || check != NULL)
  wpe_paint_box_keys_next(E_MESSAGE_ROW_KEYS);
 else
  wpe_paint_box_keys_next(E_MESSAGE_OK_ROW_KEYS);
 ret = series == E_MESSAGE_SERIES ? e_opt_kst_series(o) : e_opt_kst_message(o);
 wpe_paint_box_keys_next(NULL);
 return ret;
}

/**
 * e_message_not_asked - A question that may not be put now: keep its words.
 * @t: the buttons it would have had; @str: its words.
 *
 * What the user gets: a background job never opens a question over what he is
 * typing.  Between two keys a notice says what would have been asked, and
 * that nothing was done about it.
 * Return: the table's answer for a question nobody answered.
 */
static int e_message_not_asked(const E_MsgTable *t, const char *str)
{
 char words[WPE_PAINT_NOTICE_TEXT];

 wpe_ui_trace("question not asked %.40s", str);
 (void)WPE_FMT_SHOWN(words, "Not asked, the editor was busy. Do it again. The question was: %s", str);
 (void)wpe_paint_notice_keep(words, E_NOTICE_OK_BOX);
 return(e_message_table_answer(t, E_MESSAGE_NOT_DRAWN));
}

/**
 * e_message_box - The message box: its text and the buttons of a table.
 * @t: the buttons; @title: the frame's title, NULL for "Message"; @str: the
 * text; @f: the window it is shown over; @crsw: the key Enter answers with,
 * and the button the focus starts on when it is not the first; @series:
 * E_MESSAGE_SERIES for a box that is one of a row the user answers on purpose
 * (it keeps the keys typed before it), else E_MESSAGE_ONE_OFF; @check: a
 * check box above the buttons, or NULL; its state is written back.
 * Return: the table's answer for the button pressed (Esc is the Cancel
 * button's key); a box that could not be made or drawn is a question nobody
 * answered, and answers through the table's fallback.
 *
 * Ok, Yes/No/Cancel and the quit box are one box with one layout: only the
 * table differs.  The frame is widened when the buttons need more room than
 * the text.
 */
static int e_message_box(const E_MsgTable *t, const char *title, char *str,
                         FENSTER *f, int crsw, int series, E_MsgCheck *check, const E_MsgWords *words)
{
 int ret;
 E_MsgBuild b;
 W_OPTSTR *o;

 if (!wpe_paint_key_work_may())
  return(e_message_not_asked(t, str));
 o = e_init_opt_kst(f);
 if (!o)
  return(e_message_table_answer(t, E_MESSAGE_NOT_DRAWN));

 b.given = b.table = t;
 b.title = title;
 b.text = str;
 b.crsw = crsw;
 b.check = check;
 b.words = words;
 /* A question that the program may open for the user (the Yes/No/Cancel question, the quit question
    of a close request) waits for a quiet second; the quit question of Alt-X is opened in the user's
    own key turn, and his next press answers it at once. */
 o->guarded = e_message_box_guarded(t->program_asked, series);
 if (e_message_build(o, &b) != 0)
 {
  freeostr(o);
  return(e_message_table_answer(t, E_MESSAGE_NOT_DRAWN));
 }
 o->reflow = e_message_build;           /* the screen changing size: its words and buttons are cut again */
 o->reflow_ud = &b;
 if (e_message_box_refused_by_test())
 {
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  ret = E_MESSAGE_NOT_DRAWN;
 }
 else
  ret = e_message_run(o, t, check, series);
 if (check != NULL && ret != E_MESSAGE_NOT_DRAWN)
  check->on = o->sstr[0]->num;
 freeostr(o);
 return(e_message_table_answer(b.table, ret));       /* read against the layout the screen had last */
}

/* What the box of a notice says it is to the screen's owner. */
#define E_MESSAGE_NOTICE_WHAT "a notice"

/* A notice as its caller said it. */
typedef struct
{
 char    *text;
 FENSTER *f;
} EMessageSay;

/**
 * e_message_notice_work - Put the Ok box of a notice up and wait for it.
 * @data: the EMessageSay.
 *
 * The box reads keys, so it runs only where the screen's owner lets work that
 * reads keys run (wpe_paint_key_work).
 */
static void e_message_notice_work(void *data)
{
 EMessageSay *say = (EMessageSay *)data;

 (void)e_message_box(&e_msg_ok, NULL, say->text, say->f, AltO, E_MESSAGE_ONE_OFF, NULL, NULL);
}

/**
 * e_message - A message box: a notice (@sw 0) or a question (@sw not 0).
 * @sw: 0 for a notice that only says something, else a question;
 * @str: its words; @f: the window it is shown over.
 * Return: 'Y' for a notice, whether it was read or only kept; for a question
 * 'Y', 'N' or Esc.
 *
 * A notice opens only from the user's own key or at the key loop's turn (the
 * screen's key gate).  Told by a callback, a replay or a paint, it is kept and
 * shown at the turn as the same box, so it never opens over what the user is
 * typing or reading and never takes the next keys.  A question needs its
 * answer now and is asked where it is called from.
 */
int e_message(int sw, char *str, FENSTER *f)
{
 EMessageSay say;

 if (sw)
  return(e_message_box(&e_msg_ask, NULL, str, f, AltY, E_MESSAGE_ONE_OFF, NULL, NULL));
 say.text = str;
 say.f = f;
 if (wpe_paint_key_work(e_message_notice_work, &say, E_MESSAGE_NOTICE_WHAT) ==
     WPE_KEY_WORK_REFUSED)
  (void)wpe_paint_notice_keep(str, E_NOTICE_OK_BOX);
 return('Y');
}

/**
 * e_message_series - One question of a row the user answers on purpose.
 * @str: the question; @f: the window it is shown over.
 * Return: 'Y', 'N', or WPE_ESC for Cancel, Esc and a box not drawn.
 *
 * For "Replace this occurrence?" of Find/Replace, asked once per hit: the
 * user may type "y y n" at once and each key answers the box that follows,
 * as it does in a field.  Every other message box ignores what was typed
 * before it.
 */
int e_message_series(char *str, FENSTER *f)
{
 return(e_message_box(&e_msg_ask, NULL, str, f, AltY, E_MESSAGE_SERIES, NULL, NULL));
}

/**
 * e_message_default_no - A question whose Enter answers No.
 * @str: the question; @f: the window it is shown over.
 * Return: 'Y', 'N', or WPE_ESC for Cancel, Esc and a box not drawn.
 *
 * For a question whose Yes writes into a file that is not the one the user
 * opened: a hand that presses Enter without reading it leaves that file as
 * it is.  The box is e_message's, only the default differs.
 */
int e_message_default_no(char *str, FENSTER *f)
{
 return(e_message_box(&e_msg_ask, NULL, str, f, AltN, E_MESSAGE_ONE_OFF, NULL, NULL));
}

/* The question a folder's command gets: its frame, and the room it takes. */
#define E_STARTCMD_TITLE_WORDS  "Command from "
#define E_STARTCMD_TITLE_PARTS  2    /* the words and the file's path      */
#define E_STARTCMD_HEAD_FMT     "%s sets the %s to:"
#define E_STARTCMD_OWN_FMT      "Your own setting: %s"
#define E_STARTCMD_OWN_NONE     "Your own setting: (none)"
#define E_STARTCMD_FOLDER_FMT   "Folder: %s"
#define E_STARTCMD_PAGE_FMT     "Page %d of %d"
#define E_STARTCMD_PAGE_SHORT_FMT "%d/%d"
/* What a page before the last one adds: where Run it comes. */
#define E_STARTCMD_PAGE_RUN_FMT   "Page %d of %d: Run it comes on the last page"
#define E_STARTCMD_PAGE_RUN_SHORT_FMT "%d/%d: Run it on page %d"
#define E_STARTCMD_PAGE_SPACE   2    /* columns between those words and a button */
#define E_STARTCMD_BOX_MAX_W   76   /* the widest the box gets            */
#define E_STARTCMD_CUT         "Run it is not offered: the screen is too small to show what it runs."
#define E_STARTCMD_MARGIN       3    /* columns from the frame to the text */
#define E_STARTCMD_INDENT       2    /* the command's own indent           */
#define E_STARTCMD_CHROME_ROWS  6    /* frame twice, the question, the folder, the row that says
                                        how to answer a key that came too soon, the buttons */
#define E_STARTCMD_GAP_ROWS     4    /* the blank rows between the parts, when kept; one more
                                        after the command and one after the plan's lines */
#define E_STARTCMD_PAGE_ROWS    1    /* the row that says which page is shown, with its buttons */
#define E_STARTCMD_SCREEN_ROWS  2    /* the menu bar and the status row    */
#define E_STARTCMD_LOW_CHROME_ROWS  4   /* a low screen: frame twice, the row of a key too soon, the
                                           buttons; the question and the folder are read in the pages */
#define E_STARTCMD_TINY_ROWS        4   /* a screen with no row to read on: frame, one sentence, buttons */
#define E_STARTCMD_TINY         "Run it needs 8 rows"
#define E_STARTCMD_LINE_MAX    1024 /* a sentence of the box             */
#define E_STARTCMD_STATUS_MAX   512  /* a status line about the answer    */

/* What the status row says after each answer. */
#define E_STARTCMD_RAN_FMT      "running %s's %s (remembered for this folder)"
#define E_STARTCMD_MINE_FMT     "using your own %s (%s); %s's was not run"
#define E_STARTCMD_CANCEL_FMT   "%s's %s was not run"
#define E_STARTCMD_STORE_BAD    "could not read the remembered commands: asking again"
#define E_STARTCMD_NOT_KEPT     "could not remember the answer: the next run asks again"

/* The question's buttons, and what each one answers. */
#define E_STARTCMD_RUN_KEY  AltR
#define E_STARTCMD_MINE_KEY AltU
#define E_STARTCMD_NEXT_KEY BDO      /* PgDn: on to the next page          */
#define E_STARTCMD_BACK_KEY BUP      /* PgUp: back to the page before      */

/* The store could not be read: said once a session. */
static int e_startcmd_store_said;

/* What ends a row of the command when the command goes on below it. */
#define E_STARTCMD_WRAP_MARK "\\"
#define E_STARTCMD_WRAP_ROOM 1

static char *e_startcmd_shown(const char *text);

/* Rows of the box: a text, or several, cut to its width and never shortened. */
typedef struct {
 char **row;
 int *x;         /* per row: its column from the frame */
 int n;
} e_startcmd_rows;

/** e_startcmd_rows_free - Free the rows of a part. */
static void e_startcmd_rows_free(e_startcmd_rows *r)
{
 int i;

 for (i = 0; i < r->n; i++)
  free(r->row[i]);
 free(r->row);
 free(r->x);
 memset(r, 0, sizeof *r);
}

/** e_startcmd_rows_push - Append one row, taken (freed on failure).  Return: 0, or -1 out of memory. */
static int e_startcmd_rows_push(e_startcmd_rows *r, char *row, int x)
{
 char **grown = realloc(r->row, (size_t)(r->n + 1) * sizeof *grown);
 int *grown_x;

 if (grown)
  r->row = grown;
 grown_x = realloc(r->x, (size_t)(r->n + 1) * sizeof *grown_x);
 if (grown_x)
  r->x = grown_x;
 if (!row || !grown || !grown_x)
 {
  free(row);
  return(-1);
 }
 r->row[r->n] = row;
 r->x[r->n++] = x;
 return(0);
}

/**
 * e_startcmd_unit - The bytes of the next letter of a shown text that stay together on a row.
 * @p/@len: the rest of the text in its printable form, @len bytes.
 *
 * The printable form writes what cannot be drawn as an escape (\n, \x1b, \u0301, \\): an escape is one unit,
 * so a row never ends inside one, where its backslash would read as a doubled one with the wrap mark.
 */
static int e_startcmd_unit(const char *p, int len)
{
 EUtf8Cluster c;
 int escape = 2;

 if (p[0] != '\\' || len < 2)
  return(e_utf8_cluster_at((const unsigned char *)p, len, &c));
 if (p[1] == 'x')
  escape = 4;
 else if (p[1] == 'u')
  escape = 6;
 else if (p[1] == 'U')
  escape = 10;
 return(escape < len ? escape : len);
}

/**
 * e_startcmd_row_bytes - How many bytes of a shown text one row takes.
 * @p/@len: the text in its printable form, @len bytes; @cells: the row's room.
 *
 * Counted in the cells the letters are drawn in, so a letter two cells wide
 * is never drawn past the frame; at least one letter or escape is always taken.
 */
static int e_startcmd_row_bytes(const char *p, int len, int cells)
{
 int take = 0, used = 0, letter;

 while (take < len)
 {
  letter = e_startcmd_unit(p + take, len - take);
  used += wpe_fit_span_cells(p + take, letter);
  if (used > cells && take > 0)
   break;
  take += letter;
 }
 return(take);
}

/**
 * e_startcmd_word_end - Where a row that cannot hold the rest of a text ends.
 * @p: the text from the row's start; @take: the bytes the row has room for.
 *
 * What the user gets: a word is not split where it can start the next row.  The
 * blank stays on the row it ends, before the wrap mark.
 * Return: the bytes up to and with the last blank among @take, else @take (a
 * word longer than a row is cut where the row is full).
 */
static int e_startcmd_word_end(const char *p, int take)
{
 int end = take;

 while (end > 0 && p[end - 1] != ' ')
  end--;
 return(end > 0 ? end : take);
}

/**
 * e_startcmd_row_length - The bytes of a shown text that its next row holds.
 * @p/@len: the text still to show; @cells: the row's room.
 */
static int e_startcmd_row_length(const char *p, int len, int cells)
{
 int take = e_startcmd_row_bytes(p, len, cells);

 if (take == len)
  return(take);
 return(e_startcmd_word_end(p, take));
}

/**
 * e_startcmd_rows_add - Append a text to the rows, cut into rows of the box's width.
 * @r: the rows; @text: the text, as it is; @x: the column its rows start in;
 * @width: the cells from the box's margin to its other margin.
 *
 * The text is shown in its printable form and never shortened.  A row is cut
 * after a blank where it has one, else between letters, and nothing is left out,
 * so every byte of a command is on screen in the order it runs, a long option
 * and a run of blanks included.  A row the text goes on
 * after ends with E_STARTCMD_WRAP_MARK, so a blank right at the cut is seen
 * before the mark and not lost at the row's end (the printable form doubles
 * every backslash of the text, so a single one is never part of it).
 * Return: 0, or -1 out of memory.
 */
static int e_startcmd_rows_add(e_startcmd_rows *r, const char *text, int x, int width)
{
 char *shown = e_startcmd_shown(text);
 const char *p = shown, *mark;
 int rc = shown ? 0 : -1, room = width - (x - E_STARTCMD_MARGIN) - E_STARTCMD_WRAP_ROOM;
 int left = shown ? (int)strlen(shown) : 0, take;

 while (rc == 0 && left > 0)
 {
  take = e_startcmd_row_length(p, left, room);
  mark = take < left ? E_STARTCMD_WRAP_MARK : "";
  rc = e_startcmd_rows_push(r, wpe_fmt_dup("%.*s%s", take, p, mark), x);
  p += take;
  left -= take;
 }
 if (shown)
  FREE(shown);
 return(rc);
}

/** e_startcmd_rows_draw - Put rows @from up to @to of a part in the box, the first on row @y. */
static void e_startcmd_rows_draw(W_OPTSTR *o, int y, const e_startcmd_rows *r, int from, int to)
{
 int i;

 for (i = from; i < to && i < r->n; i++)
  e_add_txtstr(r->x[i], y + i - from, r->row[i], o);
}

/**
 * e_startcmd_fit - A sentence cut to the box's width.
 * @text: the sentence; @width: the room in cells; @out/@sz: receive it.
 * @path: the folder or file the sentence names, as it stands in @text, or
 * NULL for a sentence that keeps its start.
 *
 * Only for the box's own words, never for what a folder sets.  What the user
 * gets: the row that names the folder keeps its word ("Folder:") and the
 * folder's own name; the folders in between give way, and a letter is never
 * cut in the middle.
 */
static void e_startcmd_fit(const char *text, int width, char *out, size_t sz,
                           const char *path)
{
 if (path)
  (void)wpe_fit_around(out, sz, width, text, path);
 else
  (void)wpe_fit_start(out, sz, text, width);
}

/**
 * e_startcmd_shown - The printable form of a command, malloc'd.
 * @text: the command.
 * Return: the form (escapes written out), or NULL out of memory.
 */
static char *e_startcmd_shown(const char *text)
{
 size_t need = wpe_startcmd_printable(text, NULL, 0) + 1;
 char *shown = MALLOC(need);

 if (shown)
  wpe_startcmd_printable(text, shown, need);
 return(shown);
}

/**
 * e_startcmd_add_line - Put one sentence in the box, cut to its width.
 * @o: the box; @y: its row; @text: the sentence; @width: the room;
 * @path: as e_startcmd_fit.
 */
static void e_startcmd_add_line(W_OPTSTR *o, int y, const char *text, int width,
                                const char *path)
{
 char line[E_STARTCMD_LINE_MAX];

 e_startcmd_fit(text, width, line, sizeof line, path);
 e_add_txtstr(E_STARTCMD_MARGIN, y, line, o);
}

/* The answers' row: three columns from the frame, or one where the three answers would touch. */
#define E_STARTCMD_ANSWERS_WIDE 34

/**
 * e_startcmd_add_buttons - Run it (when everything is shown), Use mine (when
 * the user has his own), Cancel; the focus starts on Use mine, else on
 * Cancel, never on Run it.
 * @o: the box; @y: the buttons' row; @offer_run: 1 to offer Run it;
 * @offer_mine: 1 to offer Use mine.
 *
 * What the user gets: every answer's words are whole and apart down to a
 * screen of 32 columns.
 */
static void e_startcmd_add_buttons(W_OPTSTR *o, int y, int offer_run, int offer_mine)
{
 int w = o->xe - o->xa, narrow = w < E_STARTCMD_ANSWERS_WIDE;
 int run_x = 4, mine_x = w / 2 - 5, cancel_x = w - 11;

 if (narrow)
 {
  run_x = 2;
  mine_x = w / 2 - 4;
  cancel_x = w - 8;
 }
 if (offer_run)
  e_add_bttstr(run_x, y, 0, E_STARTCMD_RUN_KEY, "Run it", NULL, o);
 if (offer_mine)
  e_add_bttstr(mine_x, y, 0, E_STARTCMD_MINE_KEY, "Use mine", NULL, o);
 e_add_bttstr(cancel_x, y, -1, WPE_ESC, "Cancel", NULL, o);
 if (offer_mine)
 {
  o->crsw = E_STARTCMD_MINE_KEY;      /* Enter on no button */
  o->bgsw = E_STARTCMD_MINE_KEY;      /* the focus as the box opens */
  return;
 }
 o->crsw = WPE_ESC;
 o->bgsw = WPE_ESC;
}

/* What the box shows: the shared form of a folder's command and of a plan. */
typedef struct {
 const char *source;   /* the title's file: "./xwperc", "demo.prj"             */
 const char *head;     /* "This folder's xwperc sets the C compiler to:"       */
 const char *text;     /* the command, shown whole in rows                     */
 const char *own;      /* the user's own, or NULL                              */
 const char *folder;   /* the folder the answer is kept for                    */
 const char *key;      /* the trace's key                                      */
 char **extra;         /* the plan's lines below the command, or NULL          */
 int nextra;
 int offer_mine;       /* the user has a plan of his own "Use mine" can start  */
 int withhold_run;     /* something the plan runs is not shown whole            */
 const char *reason;   /* why Run it is missing, or NULL                       */
} e_startcmd_view;

/* The parts of the box that say what a start is, each cut into rows: none of
   them is ever shortened.  What does not fit the screen is read in pages. */
typedef struct {
 e_startcmd_rows command;
 e_startcmd_rows lines;       /* the plan's                                        */
 e_startcmd_rows reason;      /* why Run it is missing                             */
 e_startcmd_rows own;         /* what "Use mine" starts, or that there is none     */
 e_startcmd_rows head;        /* the question, read in the pages of a low screen   */
 e_startcmd_rows folder;      /* the folder, likewise                              */
} e_startcmd_parts;

/** e_startcmd_parts_free - Free the rows of the parts. */
static void e_startcmd_parts_free(e_startcmd_parts *p)
{
 e_startcmd_rows_free(&p->command);
 e_startcmd_rows_free(&p->lines);
 e_startcmd_rows_free(&p->reason);
 e_startcmd_rows_free(&p->own);
 e_startcmd_rows_free(&p->head);
 e_startcmd_rows_free(&p->folder);
}

/**
 * e_startcmd_folder_add - The folder the answer is kept for, in one row, cut as the tall box cuts it.
 * Return: 0, or -1 out of memory.
 */
static int e_startcmd_folder_add(e_startcmd_rows *r, const char *folder, int width)
{
 char line[E_STARTCMD_LINE_MAX], row[E_STARTCMD_LINE_MAX];

 WPE_FMT_SHOWN(line, E_STARTCMD_FOLDER_FMT, folder);
 e_startcmd_fit(line, width, row, sizeof row, folder);
 return(e_startcmd_rows_push(r, wpe_fmt_dup("%s", row), E_STARTCMD_MARGIN));
}

/** e_startcmd_own_add - The user's own setting, as the box names it.  Return: 0, or -1 out of memory. */
static int e_startcmd_own_add(e_startcmd_rows *r, const char *own, int width)
{
 char *line;
 int rc;

 if (!own || !*own)
  return(e_startcmd_rows_add(r, E_STARTCMD_OWN_NONE, E_STARTCMD_MARGIN, width));
 if (!(line = wpe_fmt_dup(E_STARTCMD_OWN_FMT, own)))
  return(-1);
 rc = e_startcmd_rows_add(r, line, E_STARTCMD_MARGIN, width);
 free(line);
 return(rc);
}

/**
 * e_startcmd_parts_make - Cut everything the box has to say into rows.
 * @p: receives them (e_startcmd_parts_free); @v: the view; @width: the room.
 * Return: 0, or -1 out of memory: nothing may then be asked, because a row
 * that is missing would be one the user did not read.
 */
static int e_startcmd_parts_make(e_startcmd_parts *p, const e_startcmd_view *v, int width)
{
 int i, rc;

 memset(p, 0, sizeof *p);
 rc = e_startcmd_rows_add(&p->command, v->text, E_STARTCMD_MARGIN + E_STARTCMD_INDENT, width);
 for (i = 0; i < v->nextra && rc == 0; i++)
  rc = e_startcmd_rows_add(&p->lines, v->extra[i], E_STARTCMD_MARGIN, width);
 if (rc == 0 && v->reason)
  rc = e_startcmd_rows_add(&p->reason, v->reason, E_STARTCMD_MARGIN, width);
 if (rc == 0)
  rc = e_startcmd_own_add(&p->own, v->own, width);
 if (rc == 0)
  rc = e_startcmd_rows_add(&p->head, v->head, E_STARTCMD_MARGIN, width);
 if (rc == 0)
  rc = e_startcmd_folder_add(&p->folder, v->folder, width);
 return(rc);
}

/**
 * e_startcmd_box_width - How wide the box is on this screen.
 */
static int e_startcmd_box_width(void)
{
 int width = MAXSCOL - 4;

 if (width > E_STARTCMD_BOX_MAX_W)
  width = E_STARTCMD_BOX_MAX_W;
 return(width);
}

/**
 * e_startcmd_title - The title of the question a folder's command gets.
 * @title/@n: the storage; @source: the file the command comes from, a path;
 * @xa/@xe: the box's left and right columns.
 *
 * What the user gets: the title says where the command comes from, and a
 * file in a long folder keeps its name and the folders next to it, with ...
 * for the rest, instead of the frame cutting the name off the end.
 */
static void e_startcmd_title(char *title, size_t n, const char *source, int xa, int xe)
{
 WpeFitPart parts[E_STARTCMD_TITLE_PARTS];
 int room = e_frame_title_room(xa, xe, 0);

 parts[0].text = E_STARTCMD_TITLE_WORDS;
 parts[0].how = WPE_FIT_KEEP;
 parts[0].keep_tail = 0;
 parts[1].text = source;
 parts[1].how = WPE_FIT_PATH;
 parts[1].keep_tail = 0;
 (void)wpe_fit_line(title, n, room, parts, E_STARTCMD_TITLE_PARTS);
}

/* How tall the screen is for this box. */
typedef enum {
 E_STARTCMD_TALL,      /* the question and the folder stand above and below what is read   */
 E_STARTCMD_LOW,       /* they are read in the pages, so the buttons stay on the screen    */
 E_STARTCMD_TINY_BOX   /* no row to read on: one sentence, his own setting and Cancel      */
} E_StartcmdHeight;

/* One drawing of the question's box: everything it says, or one page of it. */
typedef struct {
 e_startcmd_parts *parts;
 const e_startcmd_view *asked;   /* what the caller asked to show: the view for the screen is made from it each time */
 int gap;        /* 1 when the blank rows between the parts are kept, 0 on a short screen */
 int body;         /* the rows between the question and Folder:                             */
 int page, pages;  /* which page, from 0; one page is the whole box, with no page row        */
 int width;        /* the box's width the rows of @parts were last laid out for, 0 before   */
 E_StartcmdHeight height_class;   /* how much of the box this screen has rows for           */
 int offer_run;    /* Run it is on this page: everything was read, and nothing withholds it   */
 int run_ok;       /* Run it may be offered at all: something to run, and nothing withholds it */
 int letters_off;  /* it opened by itself: no plain letter answers it, on any page           */
} e_startcmd_sheet;

/** e_startcmd_body_rows - The rows everything the box says takes, with the blanks between the parts when @gap is 1. */
static int e_startcmd_body_rows(const e_startcmd_parts *p, int gap)
{
 int rows = p->command.n + p->lines.n + p->reason.n + p->own.n;

 if (p->command.n)
  rows += gap;
 if (p->lines.n)
  rows += gap;
 return(rows);
}

/** e_startcmd_body_draw - Draw everything the box says from row @y on. */
static void e_startcmd_body_draw(W_OPTSTR *o, int y, const e_startcmd_parts *p, int gap)
{
 e_startcmd_rows_draw(o, y, &p->command, 0, p->command.n);
 y += p->command.n;
 if (p->command.n)
  y += gap;
 e_startcmd_rows_draw(o, y, &p->lines, 0, p->lines.n);
 y += p->lines.n;
 if (p->lines.n)
  y += gap;
 e_startcmd_rows_draw(o, y, &p->reason, 0, p->reason.n);
 e_startcmd_rows_draw(o, y + p->reason.n, &p->own, 0, p->own.n);
}

/**
 * e_startcmd_page_draw - Draw one page of what the box says from row @y on.
 * @from: the first row of the page, counted over all the parts; @rows: its rows.
 *
 * The sentence that says why Run it is missing comes first, so a user who
 * does not read on has seen it.
 */
static void e_startcmd_page_draw(W_OPTSTR *o, int y, const e_startcmd_parts *p, E_StartcmdHeight tall,
                                 int from, int rows)
{
 int low = tall == E_STARTCMD_LOW;
 const e_startcmd_rows *part[] = { &p->reason, low ? &p->head : NULL, &p->command, &p->lines, &p->own,
                                   low ? &p->folder : NULL };
 int i, to = from + rows, first;

 for (i = 0; i < (int)(sizeof part / sizeof part[0]); i++)
 {
  if (!part[i])
   continue;
  first = from > 0 ? from : 0;
  if (to > first)
   e_startcmd_rows_draw(o, y + first - from, part[i], first, to);
  from -= part[i]->n;
  to -= part[i]->n;
 }
}

/**
 * e_startcmd_add_page_words - Put the page's number before the buttons.
 * @o/@y: the box and the row; @line: the words; @room: the cells they have from the text's margin.
 *
 * In a narrow box "10/12" is wider than that room; it starts next to the frame then, so the number stays.
 */
static void e_startcmd_add_page_words(W_OPTSTR *o, int y, char *line, int room)
{
 int len = (int)strlen(line);

 if (len <= room)
  e_add_txtstr(E_STARTCMD_MARGIN, y, line, o);
 else if (len <= room + E_STARTCMD_MARGIN - 2)   /* the blank before them is off the frame */
  e_add_txtstr(2, y, line, o);
}

/**
 * e_startcmd_page_words - What the page row says.
 * @line/@n: receive the words; @s: the drawing; @room: the cells they have.
 *
 * What the user gets: a page before the one with Run it says where Run it
 * comes, so he does not look for a button that is not there yet; where that
 * has no room, the page's number alone.  A question that offers no Run it
 * promises none.
 */
static void e_startcmd_page_words(char *line, size_t n, const e_startcmd_sheet *s, int room)
{
 int page = s->page + 1;

 if (s->run_ok && page < s->pages)
 {
  wpe_fmt_shown(line, n, E_STARTCMD_PAGE_RUN_FMT, page, s->pages);
  if ((int)strlen(line) <= room)
   return;
  wpe_fmt_shown(line, n, E_STARTCMD_PAGE_RUN_SHORT_FMT, page, s->pages, s->pages);
  if ((int)strlen(line) <= room)
   return;
 }
 wpe_fmt_shown(line, n, E_STARTCMD_PAGE_FMT, page, s->pages);
 if ((int)strlen(line) > room)
  wpe_fmt_shown(line, n, E_STARTCMD_PAGE_SHORT_FMT, page, s->pages);
}

/**
 * e_startcmd_add_page_row - The row that says which page this is, with the buttons that turn it.
 *
 * What the user gets: the buttons are whole on every screen; where the words
 * have no room beside them they are said in fewer letters ("2/5"), and are
 * left out rather than covered.
 */
static void e_startcmd_add_page_row(W_OPTSTR *o, int y, const e_startcmd_sheet *s)
{
 char line[E_STARTCMD_LINE_MAX];
 int w = o->xe - o->xa, back_x = w - 17, next_x = w - 9, room;

 if (s->page > 0)
  room = back_x - E_STARTCMD_PAGE_SPACE - E_STARTCMD_MARGIN;
 else
  room = next_x - E_STARTCMD_PAGE_SPACE - E_STARTCMD_MARGIN;
 e_startcmd_page_words(line, sizeof line, s, room);
 wpe_ui_trace("startcmd page words %s", line);
 e_startcmd_add_page_words(o, y, line, room);
 if (s->page > 0)
  e_add_bttstr(back_x, y, 0, E_STARTCMD_BACK_KEY, "Back", NULL, o);
 if (s->page + 1 < s->pages)
 {
  e_add_bttstr(next_x, y, 0, E_STARTCMD_NEXT_KEY, "Next", NULL, o);
  o->crsw = E_STARTCMD_NEXT_KEY;      /* Enter reads on: it answers nothing */
  o->bgsw = E_STARTCMD_NEXT_KEY;
 }
}

/**
 * e_startcmd_ask_for_window - Run the question box @o, asked from window @f.
 *
 * What the user gets: what he types for his file while the box is up is given
 * to this window when the box is gone, not to one the answer brought up.
 * Return: what the box answered.
 */
static int e_startcmd_ask_for_window(FENSTER *f, W_OPTSTR *o)
{
 ECNT *cn = f->ed;
 FENSTER *seen = (cn && cn->mxedt >= 1) ? cn->f[cn->mxedt] : f;
 int ret;

 WPE_FMT_SHOWN(o->text_file, "%s", e_window_file_name(seen));
 wpe_paint_question_window(seen);     /* he types into the window he sees under the box */
 ret = e_opt_kst_message(o);
 wpe_paint_question_window(NULL);
 return(ret);
}

/** e_startcmd_box_height - The rows the box takes, frame included, on a screen of the sheet's kind. */
static int e_startcmd_box_height(const e_startcmd_sheet *s)
{
 int page_row = s->pages > 1 ? E_STARTCMD_PAGE_ROWS : 0;

 if (s->height_class == E_STARTCMD_TINY_BOX)
  return(E_STARTCMD_TINY_ROWS);
 if (s->height_class == E_STARTCMD_LOW)
  return(E_STARTCMD_LOW_CHROME_ROWS + page_row + s->body);
 return(E_STARTCMD_CHROME_ROWS + E_STARTCMD_GAP_ROWS * s->gap + page_row + s->body);
}

/**
 * e_startcmd_fill_low - The words and buttons of a low screen: the page, the row of a key too soon, the answers.
 *
 * What the user gets: every answer stays on the screen; the question and the folder are read in the pages.
 */
static void e_startcmd_fill_low(W_OPTSTR *o, const e_startcmd_view *v, const e_startcmd_sheet *s)
{
 int top = s->pages > 1 ? 1 + E_STARTCMD_PAGE_ROWS : 1;

 e_startcmd_page_draw(o, top, s->parts, s->height_class, s->page * s->body, s->body);
 o->guard_row = top + s->body;
 e_startcmd_add_buttons(o, o->guard_row + 1, s->offer_run, v->offer_mine);
 if (s->pages > 1)
  e_startcmd_add_page_row(o, 1, s);
}

/**
 * e_startcmd_fill_tiny - No row to read on: say why Run it is not there, and give the other answers.
 *
 * What the user gets: a reason that no taller window would lift (the screen's width, a plan too long to read)
 * is the one said; else the rows the text needs.
 */
static void e_startcmd_fill_tiny(W_OPTSTR *o, const e_startcmd_view *v, int text_w)
{
 const char *why = v->reason && *v->reason ? v->reason : E_STARTCMD_TINY;

 e_startcmd_add_line(o, 1, why, text_w, NULL);
 o->guard_row = 1;
 e_startcmd_add_buttons(o, E_STARTCMD_TINY_ROWS - 2, 0, v->offer_mine);
}

/** e_startcmd_fill_tall - The question, the text in one box or a page of it, the folder and the answers. */
static void e_startcmd_fill_tall(W_OPTSTR *o, const e_startcmd_view *v, const e_startcmd_sheet *s, int text_w)
{
 char line[E_STARTCMD_LINE_MAX];
 int paged = s->pages > 1, y;

 e_startcmd_add_line(o, 1 + s->gap, v->head, text_w, NULL);
 y = 2 + 2 * s->gap;
 if (paged)
  e_startcmd_page_draw(o, y + E_STARTCMD_PAGE_ROWS, s->parts, s->height_class, s->page * s->body, s->body);
 else
  e_startcmd_body_draw(o, y, s->parts, s->gap);
 y = o->ye - o->ya - 3 - 2 * s->gap;      /* Folder:, the guard's row, the buttons and the frame end the box */
 WPE_FMT_SHOWN(line, E_STARTCMD_FOLDER_FMT, v->folder);
 e_startcmd_add_line(o, y, line, text_w, v->folder);
 o->guard_row = y + 1;
 e_startcmd_add_buttons(o, y + 2 + 2 * s->gap, s->offer_run, v->offer_mine);
 if (paged)
  e_startcmd_add_page_row(o, 2, s);
}

/**
 * e_startcmd_sheet_fill - Put the box, or one page of it, in a dialog: frame, title, words and buttons.
 * @o: the dialog; @v: the view; @s: the drawing; @title/@title_size: the storage the dialog keeps the title in.
 *
 * Run at the opening and by e_startcmd_rebuild when the screen changes size.
 */
static void e_startcmd_sheet_fill(W_OPTSTR *o, const e_startcmd_view *v, const e_startcmd_sheet *s,
                                  char *title, size_t title_size)
{
 int width = e_startcmd_box_width(), text_w = width - 2 * E_STARTCMD_MARGIN;
 int height = e_startcmd_box_height(s);

 o->xa = (MAXSCOL - width) / 2;
 o->xe = o->xa + width;
 o->ya = (MAXSLNS - height) / 2;
 if (o->ya < 1)
  o->ya = 1;
 o->ye = o->ya + height - 1;
 o->bgsw = 0;
 e_startcmd_title(title, title_size, v->source, o->xa, o->xe);
 o->name = title;
 if (s->height_class == E_STARTCMD_TINY_BOX)
  e_startcmd_fill_tiny(o, v, text_w);
 else if (s->height_class == E_STARTCMD_LOW)
  e_startcmd_fill_low(o, v, s);
 else
  e_startcmd_fill_tall(o, v, s, text_w);
}

/**
 * e_startcmd_reading_row - The row of text the user is reading, for the layout about to be chosen.
 * @s: the sheet as he last saw it; its parts are cut for the width now.
 *
 * What the user gets: after a new size he is never past a row he has not seen.  A wider box cuts the text
 * into fewer rows, so it is read from the start again; a low screen had the question in its pages, which a
 * taller one does not, so those rows are not counted.
 * Return: the row, counted over the pages; 0 when the box was not paged or is wider now.
 */
static int e_startcmd_reading_row(e_startcmd_sheet *s)
{
 int width = e_startcmd_box_width(), wider = width > s->width;
 int row = s->pages > 1 ? s->page * s->body : 0;

 s->width = width;
 if (s->height_class == E_STARTCMD_LOW)
  row -= s->parts->head.n;
 return(wider || row < 0 ? 0 : row);
}

/**
 * e_startcmd_choose_layout - Choose how the question is drawn on the screen as it is.
 * @s: the sheet; its parts are cut for the width now; receives the gap, the body, the pages, the page and
 * whether Run it is on it.
 *
 * What the user gets: everything fits one box when the screen has the rows; the blank rows go first, and
 * what still does not fit is read in pages.  The page the user is on is kept by its place in the text, not by
 * its number, when the screen changes size, and Run it stands only on the last page, so a new size can take
 * it away from the page he reads or bring it back.
 */
static void e_startcmd_choose_layout(e_startcmd_sheet *s)
{
 int avail = MAXSLNS - E_STARTCMD_SCREEN_ROWS - E_STARTCMD_CHROME_ROWS;
 int first_row = e_startcmd_reading_row(s);                 /* where he is reading, counted in rows of text */
 int rows;

 s->pages = 1;
 s->page = 0;
 s->height_class = E_STARTCMD_TALL;
 for (s->gap = 1; s->gap >= 0; s->gap--)     /* the blank rows go first */
 {
  s->body = e_startcmd_body_rows(s->parts, s->gap);
  if (s->body + E_STARTCMD_GAP_ROWS * s->gap <= avail)
  {
   s->offer_run = s->run_ok;
   return;
  }
 }
 s->gap = 0;
 rows = e_startcmd_body_rows(s->parts, 0);
 s->body = MAXSLNS - E_STARTCMD_SCREEN_ROWS - E_STARTCMD_CHROME_ROWS - E_STARTCMD_PAGE_ROWS;
 if (s->body < 1)
 {
  s->height_class = E_STARTCMD_LOW;
  s->body = MAXSLNS - E_STARTCMD_SCREEN_ROWS - E_STARTCMD_LOW_CHROME_ROWS - E_STARTCMD_PAGE_ROWS;
  rows += s->parts->head.n + s->parts->folder.n;
 }
 if (s->body < 1)
 {
  s->height_class = E_STARTCMD_TINY_BOX;
  s->offer_run = 0;
  return;
 }
 s->pages = (rows + s->body - 1) / s->body;
 s->page = first_row / s->body;
 if (s->page >= s->pages)
  s->page = s->pages - 1;
 s->offer_run = s->run_ok && s->page + 1 == s->pages;
}

/**
 * e_startcmd_view_for_screen - What the question says on the screen as it is.
 * @asked: what the caller wants shown; @cut: the storage for the changed copy.
 * Return: @asked, or on a terminal smaller than the editor's least grid a copy that offers no Run it and
 * says why, because words and buttons cut off the screen cannot be read.  Judged at the opening and again at
 * every new size.
 */
static const e_startcmd_view *e_startcmd_view_for_screen(const e_startcmd_view *asked, e_startcmd_view *cut)
{
 if (!wpe_grid_is_cut())
  return(asked);
 *cut = *asked;
 cut->withhold_run = 1;
 if (!cut->reason || !*cut->reason)
  cut->reason = E_STARTCMD_CUT;
 return(cut);
}

/* What the question is built from for as long as it is open, so the dialog's owner can build it again. */
typedef struct {
 const e_startcmd_view *view;
 e_startcmd_sheet      *sheet;
 e_startcmd_parts      *parts;
 char                   title[E_STARTCMD_LINE_MAX];
} e_startcmd_build_ctx;

/**
 * e_startcmd_rebuild - Build the question again for the screen as it is.
 * @o: the dialog; @ud: the e_startcmd_build_ctx.
 *
 * The dialog's owner runs it before it places the box when the screen changed size: the parts are cut again
 * for the new width, the layout is chosen again, the page is kept by its place in the text, and whether Run
 * it is offered is decided again, so the answer is read against the layout the user last saw.  When no memory
 * is there for the rows, what is missing is never offered to run.
 */
static int e_startcmd_rebuild(W_OPTSTR *o, void *ud)
{
 e_startcmd_build_ctx *c = ud;
 e_startcmd_view cut;
 const e_startcmd_view *v = e_startcmd_view_for_screen(c->sheet->asked, &cut);

 e_startcmd_parts_free(c->parts);
 c->sheet->run_ok = 0;
 if (e_startcmd_parts_make(c->parts, v, e_startcmd_box_width() - 2 * E_STARTCMD_MARGIN) == 0)
  c->sheet->run_ok = !v->withhold_run && c->parts->command.n > 0;   /* judged again: a screen cut now offers no Run it */
 e_startcmd_choose_layout(c->sheet);
 e_opt_free_static(o);
 e_startcmd_sheet_fill(o, v, c->sheet, c->title, sizeof c->title);
 return(0);
}

/**
 * e_startcmd_sheet_ask - Draw the box, or one page of it, and ask.
 * @f: the window it was asked from; @v: the view; @s: the drawing.
 *
 * What the user gets: every question about something a folder brings (its
 * compiler, its Arguments, its install lines, a start-up file, a server) is
 * drawn here, and none takes a plain key before a second with no key.  He
 * presses F9 or Ctrl-F9 and goes on typing for his file: no letter of that
 * text is an answer, and an answer is kept for the folder.  When the screen
 * changes size while it stands, it is built again (e_startcmd_rebuild) and @s
 * says what the user last saw.
 * Return: the key of the button pressed, WPE_ESC for Cancel.
 */
static int e_startcmd_sheet_ask(FENSTER *f, const e_startcmd_view *v, e_startcmd_sheet *s)
{
 W_OPTSTR *o = e_init_opt_kst(f);
 e_startcmd_build_ctx ctx;
 int ret;

 if (!o)
  return(WPE_ESC);
 ctx.view = v;
 ctx.sheet = s;
 ctx.parts = s->parts;
 e_startcmd_sheet_fill(o, v, s, ctx.title, sizeof ctx.title);
 o->guarded = 1;
 o->letters_off = s->letters_off;
 o->reflow = e_startcmd_rebuild;
 o->reflow_ud = &ctx;
 ret = e_startcmd_ask_for_window(f, o);
 freeostr(o);
 return(ret);
}

/**
 * e_startcmd_read_pages - Ask in pages what does not fit the screen.
 * @f: the window; @v: the view; @s: the drawing, its gap and body set here.
 *
 * What the user gets: a long command, a plan with many lines or a small
 * screen is read page by page, with PgDn and PgUp or the buttons, and
 * Run it is on the last page only, so it is never offered for something he
 * was not shown.  The pages before it offer Next, his own setting and Cancel.
 * Return: as e_startcmd_sheet_ask.
 */
static int e_startcmd_read_pages(FENSTER *f, const e_startcmd_view *v, e_startcmd_sheet *s)
{
 int ret;

 for (;;)
 {
  wpe_ui_trace("startcmd page %d/%d%s", s->page + 1, s->pages, s->offer_run ? " run" : "");
  ret = e_startcmd_sheet_ask(f, v, s);     /* a new screen size may have changed s meanwhile */
  if (ret == E_STARTCMD_NEXT_KEY && s->page + 1 < s->pages)
   s->page++;
  else if (ret == E_STARTCMD_BACK_KEY && s->page > 0)
   s->page--;
  else
   return(ret);
  s->offer_run = s->run_ok && s->page + 1 == s->pages;
 }
}

/**
 * e_startcmd_ask_parts - Ask, in one box when everything fits it, else in pages.
 * Return: as e_startcmd_sheet_ask.
 *
 * One loop serves both: a box that fits is a single page, with no key that turns it.
 */
static int e_startcmd_ask_parts(FENSTER *f, const e_startcmd_view *v, e_startcmd_sheet *s)
{
 e_startcmd_choose_layout(s);
 return(e_startcmd_read_pages(f, v, s));
}

/**
 * e_startcmd_show - Show a folder's command, or a start plan, and ask.
 * @f: the window it was asked from; @asked: what to show.
 *
 * The command and every line of the plan are shown whole, every control byte
 * written out, so what the user approves is what runs.  What does not fit
 * the screen is read in pages (e_startcmd_read_pages).  A question that
 * names nothing to run, that could not be made whole, or that a very small
 * screen cuts, offers no Run it.
 * Return: WPE_STARTCMD_RUN, WPE_STARTCMD_USE_OWN or WPE_STARTCMD_CANCEL.
 */
static int e_startcmd_show(FENSTER *f, const e_startcmd_view *asked)
{
 e_startcmd_view cut;
 const e_startcmd_view *v = e_startcmd_view_for_screen(asked, &cut);
 e_startcmd_parts parts;
 e_startcmd_sheet s;
 char *shown;
 int ret = WPE_ESC;

 memset(&s, 0, sizeof s);
 s.asked = asked;
 s.parts = &parts;
 s.letters_off = !wpe_paint_opens_in_key_turn();   /* not at his key: nothing he types for his file starts it */
 if (e_startcmd_parts_make(&parts, v, e_startcmd_box_width() - 2 * E_STARTCMD_MARGIN) == 0)
 {
  s.run_ok = !v->withhold_run && parts.command.n > 0;
  shown = e_startcmd_shown(v->text);
  wpe_ui_trace("startcmd ask %s %s%s", v->key, shown ? shown : "", s.run_ok ? "" : " (no run)");
  if (shown)
   FREE(shown);
  ret = e_startcmd_ask_parts(f, v, &s);
 }
 e_startcmd_parts_free(&parts);
 if (ret == E_STARTCMD_RUN_KEY && s.offer_run && !wpe_grid_is_cut())    /* last guard: no answer to a cut screen */
  return(WPE_STARTCMD_RUN);
 if (ret == E_STARTCMD_MINE_KEY && v->offer_mine)
  return(WPE_STARTCMD_USE_OWN);
 return(WPE_STARTCMD_CANCEL);
}

/**
 * e_startcmd_ask - Show a folder's command and ask whether to run it.
 * @f: the window the command was asked from; @c: the command.
 * Return: as e_startcmd_show.
 */
static int e_startcmd_ask(FENSTER *f, const E_STARTCMD *c)
{
 e_startcmd_view v;
 char head[E_STARTCMD_LINE_MAX];

 snprintf(head, sizeof head, E_STARTCMD_HEAD_FMT, c->who, c->what);
 memset(&v, 0, sizeof v);
 v.source = c->source;
 v.head = head;
 v.text = c->text;
 v.own = c->own;
 v.folder = c->folder;
 v.key = c->key;
 v.offer_mine = 1;
 return(e_startcmd_show(f, &v));
}

/**
 * e_startcmd_say - Put a line about the answer on the status row.
 * @f: the window; @text: the line.
 */
static void e_startcmd_say(FENSTER *f, const char *text)
{
 wpe_paint_trace_say(text);
 e_status_hold(text);
 e_status_paint(f->ed->fb, text);
 e_refresh();
}

/**
 * e_startcmd_say_answer - Tell the user which command now runs, and why.
 * @f: the window; @c: the command; @verdict: the answer;
 * @remembered: 1 when the answer was just kept for this folder.
 */
static void e_startcmd_say_answer(FENSTER *f, const E_STARTCMD *c, int verdict,
                                  int remembered)
{
 char line[E_STARTCMD_STATUS_MAX], own[E_STARTCMD_STATUS_MAX];

 own[0] = '\0';
 if (c->own)
  wpe_startcmd_printable(c->own, own, sizeof own);
 if (verdict != WPE_STARTCMD_CANCEL && !remembered)
  snprintf(line, sizeof line, "%s", E_STARTCMD_NOT_KEPT);
 else if (verdict == WPE_STARTCMD_RUN)
  snprintf(line, sizeof line, E_STARTCMD_RAN_FMT, c->source, c->what);
 else if (verdict == WPE_STARTCMD_USE_OWN)
  snprintf(line, sizeof line, E_STARTCMD_MINE_FMT, c->what, own, c->source);
 else
  snprintf(line, sizeof line, E_STARTCMD_CANCEL_FMT, c->source, c->what);
 e_startcmd_say(f, line);
}

/* The notice of a start nobody could be asked about: what to do comes first, so
   a long command is what a narrow screen cuts. */
#define E_STARTCMD_UNASKED_FMT "Not started, it needs your word. Start it again: %s"
/* The bottom row while a question the build left for the turn is open. */
#define E_STARTCMD_WAITS "The start waits for your answer"

/**
 * e_startcmd_unasked - Is this a place where the question may not open?
 * @f: the window; @shown: the command, as the box would show it.
 *
 * What the user gets: a box that opened inside a callback would stand over the
 * dialog he is in and take the keys he is typing, and one of them could start a
 * folder's command.  There the answer is no, nothing starts, and a notice says
 * so between two keys.  The commands that build first ask at his key or wait
 * for the key loop's turn, so only a start nobody waits for ends here.  At that
 * turn the bottom row says that the start waits for him: he pressed the key a
 * while ago.
 * Return: 1 when the answer is no (the notice is kept), 0 to ask.
 */
static int e_startcmd_unasked(FENSTER *f, const char *shown)
{
 char line[E_STARTCMD_LINE_MAX];

 if (wpe_paint_key_work_may())
 {
  if (!wpe_paint_opens_in_key_turn())
   e_startcmd_say(f, E_STARTCMD_WAITS);
  return(0);
 }
 WPE_FMT_SHOWN(line, E_STARTCMD_UNASKED_FMT, shown);
 e_message(0, line, f);
 return(1);
}

/** e_startcmd_answer_word - The trace's word for an answer. */
static const char *e_startcmd_answer_word(int verdict)
{
 if (verdict == WPE_STARTCMD_RUN)
  return("run");
 if (verdict == WPE_STARTCMD_USE_OWN)
  return("own");
 return("cancel");
}

/**
 * e_startcmd_say_store_bad - Say once that the remembered answers could not
 * be read, so the user knows why a folder he answered for asks again.
 * @f: the window.
 */
static void e_startcmd_say_store_bad(FENSTER *f)
{
 if (e_startcmd_store_said)
  return;
 if (wpe_startcmd_last_store_state() != WPE_STARTCMD_STORE_BAD)
  return;
 e_startcmd_store_said = 1;
 e_startcmd_say(f, E_STARTCMD_STORE_BAD);
}

/**
 * e_startcmd_approve - Ask before running a command a project folder names.
 * @f: the window the command was asked from; @c: the command, the folder
 * and the file that named it, and the user's own command.
 *
 * Called by every site that starts a program a start-folder xwperc or a
 * project file can name (the print command, a language's compile and link
 * line, the debugger), just before it starts the child.  A cloned project
 * could otherwise run a program of its own on the user's first F9: the user
 * now sees the command and chooses.  His own command, the built-in default
 * and a command he answered for in this folder run without a question; a
 * changed command asks again.  The answer is kept in his state folder.
 * Return: WPE_STARTCMD_RUN (start the folder's command),
 * WPE_STARTCMD_USE_OWN (start @c->own instead) or WPE_STARTCMD_CANCEL
 * (start nothing).
 */
int e_startcmd_approve(FENSTER *f, const E_STARTCMD *c)
{
 int verdict, answer, kept;

 if (!c || !c->folder || !c->text)
  return(WPE_STARTCMD_RUN);
 verdict = wpe_startcmd_check(c->folder, c->key, c->text);
 if (verdict == WPE_STARTCMD_RUN)
 {
  wpe_ui_trace("startcmd run %s", c->key);
  return(verdict);
 }
 if (verdict == WPE_STARTCMD_USE_OWN)
 {
  wpe_ui_trace("startcmd remembered %s own", c->key);
  e_startcmd_say_answer(f, c, verdict, 1);
  return(verdict);
 }
 if (e_startcmd_unasked(f, c->text))
 {
  wpe_ui_trace("startcmd unasked %s", c->key);
  return(WPE_STARTCMD_CANCEL);
 }
 e_startcmd_say_store_bad(f);
 verdict = e_startcmd_ask(f, c);
 wpe_ui_trace("startcmd answer %s %s", c->key, e_startcmd_answer_word(verdict));
 if (verdict == WPE_STARTCMD_CANCEL)
 {
  e_startcmd_say_answer(f, c, verdict, 0);
  return(verdict);
 }
 if (verdict == WPE_STARTCMD_RUN)
  answer = WPE_STARTCMD_YES;
 else
  answer = WPE_STARTCMD_NO;
 kept = wpe_startcmd_remember(c->folder, c->key, c->text, answer) == 0;
 e_startcmd_say_answer(f, c, verdict, kept);
 return(verdict);
}

/**
 * e_startcmd_typed - A command the user set in Options counts as his own.
 * @folder: the folder whose file the options came from, or NULL;
 * @key: the key; @text: the command he set.
 *
 * Saving the Programming, Print or Debugger options with a command the
 * user typed records a yes for it, in this folder: he is not asked about
 * what he has just written himself, now or after the next start.
 */
void e_startcmd_typed(const char *folder, const char *key, const char *text)
{
 if (!key || !text)
  return;
 wpe_startcmd_note_own(key, text);
 if (folder && *text)
  wpe_startcmd_remember(folder, key, text, WPE_STARTCMD_YES);
}

/* The plan's lines in the box, and what the status row says about it. */
#define E_STARTPLAN_FROM_FMT     "From %s: %s = %s"
#define E_STARTPLAN_FROM_EXP_FMT "From %s: %s = %s -> %s"
#define E_STARTPLAN_WRITES       "Writes outside this folder:"
#define E_STARTPLAN_READS        "Reads outside this folder:"
#define E_STARTPLAN_PATH_FMT     "  %s"
#define E_STARTPLAN_DROPPED_FMT  "not removed: %s (outside this folder)"
#define E_STARTPLAN_INSIDE_FMT   "%d files from %s, all inside this folder"
#define E_STARTPLAN_REFUSED_FMT  "%s's %s was not run: %s"
#define E_STARTPLAN_RUNS_FMT     "Runs at start: %s (%d line%s)"
#define E_STARTPLAN_RUNS_LONG_FMT "Runs at start: %s (%ld bytes, cannot be shown whole)"
/* A debugger that starts apart runs nothing of the folder's at start: the
   files it lists are what Run it makes the editor load. */
#define E_STARTPLAN_WITH_RUN_FMT "With Run it: %s (%d line%s)"
#define E_STARTPLAN_WITH_RUN_LONG_FMT "With Run it: %s (%ld bytes, cannot be shown whole)"
/* A start-up file the system would not let the editor read: its reason. */
#define E_STARTPLAN_RUNS_REFUSED_FMT "Runs at start: %s (%s)"
#define E_STARTPLAN_WITH_RUN_REFUSED_FMT "With Run it: %s (%s)"
#define E_STARTPLAN_DEBUGS_FMT   "Debugs: %s"
#define E_STARTPLAN_ENV_FMT      "Sets in its environment: %s"
#define E_STARTPLAN_GUARD_LINE \
 "No other file of the folder runs; your trusted gdb folders load."
#define E_STARTPLAN_GUARD_SOME_LINE \
 "No other file of the folder runs; not all your gdb folders load."
#define E_STARTPLAN_NO_RUN_IT_FMT "Run it is not offered: %s"
#define E_STARTPLAN_LINE_LOST     "no memory for a line that says what runs"
#define E_STARTPLAN_RUNS_LINE_FMT "    %s"
#define E_STARTPLAN_THEN_FMT     "Then runs: %s"
#define E_STARTPLAN_CHOSE_FMT    "Program chosen by %s: %s"
#define E_STARTPLAN_HONEST       "This runs the folder's own program."
#define E_STARTPLAN_HONEST_MAKE  "This runs the folder's own Makefile."

/* The lines a plan adds below its command, as they are collected: each is
   kept whole, however long, and the box shows it whole. */
typedef struct {
 char **line;
 int n;
 int lost;             /* a line could not be kept: Run it is then not offered  */
} e_startplan_lines;

/** e_startplan_line_lost_by_test - Does a test ask this line to be lost, as when no memory is there? */
static int e_startplan_line_lost_by_test(void)
{
 static int asked;
 int nth = wpe_test_fault_count(WPE_TEST_FAULT_START_PLAN_LINE);

 return(nth != 0 && ++asked == nth);
}

/**
 * e_startplan_line_add - Append one line of the plan's part of the box.
 * @l: the lines; @fmt: its format, and its arguments.
 *
 * Each line also goes to the trace, so a test reads it without the box's rows.
 */
static void e_startplan_line_add(e_startplan_lines *l, const char *fmt, ...) WPE_FMT_PRINTF(2, 3);
static void e_startplan_line_add(e_startplan_lines *l, const char *fmt, ...)
{
 char *text, **grown = realloc(l->line, (size_t)(l->n + 1) * sizeof *grown);
 va_list ap;

 va_start(ap, fmt);
 text = wpe_fmt_vdup(fmt, ap);
 va_end(ap);
 if (grown)
  l->line = grown;
 if (!grown || !text || e_startplan_line_lost_by_test())
 {
  free(text);
  l->lost = 1;
  return;
 }
 l->line[l->n++] = text;
 wpe_ui_trace("startplan line %s", text);
}

/** e_startplan_lines_free - Free the plan's lines. */
static void e_startplan_lines_free(e_startplan_lines *l)
{
 int i;

 for (i = 0; i < l->n; i++)
  free(l->line[i]);
 free(l->line);
 memset(l, 0, sizeof *l);
}

/**
 * e_startplan_lines_values - "From <file>: KEY = value" for each value a
 * folder file set, its expansion beside it.
 */
static void e_startplan_lines_values(e_startplan_lines *l, const WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->nvalue; i++)
 {
  const WpeStartValue *v = &p->value[i];
  if (v->expanded)
   e_startplan_line_add(l, E_STARTPLAN_FROM_EXP_FMT, v->file, v->key,
                        v->raw, v->expanded);
  else
   e_startplan_line_add(l, E_STARTPLAN_FROM_FMT, v->file, v->key, v->raw);
 }
}

/**
 * e_startplan_lines_outside - Each path a folder value puts outside its
 * folder, under the heading of what the start does with it.
 * @l: the lines; @p: the plan; @role: WPE_PATH_WRITE or WPE_PATH_INPUT;
 * @heading: the line above them.
 */
static void e_startplan_lines_outside(e_startplan_lines *l, const WpeStartPlan *p, int role,
                                      const char *heading)
{
 int i, said = 0;

 for (i = 0; i < p->npath; i++)
 {
  const WpeStartPath *s = &p->path[i];
  if (s->role != role || s->from != WPE_FROM_FOLDER || s->inside)
   continue;
  if (!said)
   e_startplan_line_add(l, "%s", heading);
  said = 1;
  e_startplan_line_add(l, E_STARTPLAN_PATH_FMT, s->resolved);
 }
}

/** e_startplan_lines_dropped - A line for each removal outside, not done. */
static void e_startplan_lines_dropped(e_startplan_lines *l, const WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->npath; i++)
  if (p->path[i].dropped)
   e_startplan_line_add(l, E_STARTPLAN_DROPPED_FMT, p->path[i].resolved);
}

/**
 * e_startplan_text_lines - How many lines a start-up file's text has.
 * @text: the text; a last line without its line end counts.
 */
static int e_startplan_text_lines(const char *text)
{
 int n = 0;

 for (; text && *text; text++)
  if (*text == '\n' || !text[1])
   n++;
 return(n);
}

/**
 * e_startplan_lines_file_text - A start-up file's lines, each indented,
 * every control byte written out when the box shows it.
 * @l: the lines; @text: the file's text.
 *
 * A line wider than the box (a harmless command, blanks, then another one
 * past the edge) goes on in the next rows, so it is read whole.
 */
static void e_startplan_lines_file_text(e_startplan_lines *l, const char *text)
{
 const char *end;
 char *line;

 while (text && *text)
 {
  end = strchr(text, '\n');
  if (!end)
   end = text + strlen(text);
  line = wpe_fmt_dup_bytes(text, (size_t)(end - text));
  if (line)
   e_startplan_line_add(l, E_STARTPLAN_RUNS_LINE_FMT, line);
  else
   l->lost = 1;
  free(line);
  text = *end ? end + 1 : end;
 }
}

/**
 * e_startplan_runs_line - The sentence that names one start-up file the tool
 * runs, how many lines it has, or that it is too long to be read in full.
 * @l: the lines; @apart: 1 when the debugger starts apart from the folder
 * (the sentence then says what Run it loads); @s: the file; @n: its lines.
 */
static void e_startplan_runs_line(e_startplan_lines *l, int apart,
                                  const WpeStartPath *s, int n)
{
 const char *plural = "s";

 if (n == 1)
  plural = "";
 if (s->refused && !s->embedded && apart)
  e_startplan_line_add(l,
                       E_STARTPLAN_WITH_RUN_REFUSED_FMT, s->path,
                       wpe_path_refused_reason(s->refused));
 else if (s->refused && !s->embedded)
  e_startplan_line_add(l,
                       E_STARTPLAN_RUNS_REFUSED_FMT, s->path,
                       wpe_path_refused_reason(s->refused));
 else if (s->too_long && apart)
  e_startplan_line_add(l, E_STARTPLAN_WITH_RUN_LONG_FMT,
                       s->path, s->length);
 else if (s->too_long)
  e_startplan_line_add(l, E_STARTPLAN_RUNS_LONG_FMT,
                       s->path, s->length);
 else if (apart)
  e_startplan_line_add(l, E_STARTPLAN_WITH_RUN_FMT,
                       s->path, n, plural);
 else
  e_startplan_line_add(l, E_STARTPLAN_RUNS_FMT,
                       s->path, n, plural);
}

/**
 * e_startplan_lines_runs - Each file the tool runs from the folder at its
 * start (./.pdbrc, ./jdb.ini, ./.gdbinit), with its lines.
 * @l: the lines; @p: the plan.
 *
 * Starting a debugger in a cloned folder used to run whatever commands the
 * folder's start-up file held, unseen: the user now reads them first, and
 * the condition under which the tool runs one when it does not always.
 */
static void e_startplan_lines_runs(e_startplan_lines *l, const WpeStartPlan *p)
{
 int i, apart = wpe_startplan_is_apart(p);

 for (i = 0; i < p->npath; i++)
 {
  const WpeStartPath *s = &p->path[i];
  if (s->role != WPE_PATH_READS)
   continue;
  e_startplan_runs_line(l, apart, s, e_startplan_text_lines(s->content));
  if (s->note)
   e_startplan_line_add(l, "  %s", s->note);
  e_startplan_lines_file_text(l, s->content);
 }
}

/**
 * e_startplan_lines_input - What the editor will write to the tool once it
 * runs, built from a value ("Then runs: r --verbose").
 * @l: the lines; @p: the plan.
 */
static void e_startplan_lines_input(e_startplan_lines *l, const WpeStartPlan *p)
{
 int i;

 for (i = 0; i < p->ninput; i++)
  if (p->input[i].from != WPE_FROM_EDITOR)
   e_startplan_line_add(l, E_STARTPLAN_THEN_FMT, p->input[i].text);
}

/**
 * e_startplan_lines_debugs - The program a debugger that starts apart is
 * told to load, in a line of its own.
 * @l: the lines; @p: the plan.
 *
 * It is no word of the command (the debugger starts with none), so the box
 * names it here: the user reads which program the session runs before he
 * says Run it.
 */
static void e_startplan_lines_debugs(e_startplan_lines *l, const WpeStartPlan *p)
{
 const char *program = wpe_startplan_program_path(p);

 if (program && wpe_startplan_is_apart(p))
  e_startplan_line_add(l, E_STARTPLAN_DEBUGS_FMT, program);
}

/**
 * e_startplan_lines_guard - What a start of gdb keeps out, in one line, since
 * the words that do it are not in the command shown.
 * @l: the lines; @p: the plan.
 *
 * What the user gets: the box says that nothing else of the folder runs, and
 * that the folders of their own that their ~/.gdbinit trusts still load, or
 * that not all of them do; Messages names those with the reason.
 */
static void e_startplan_lines_guard(e_startplan_lines *l, const WpeStartPlan *p)
{
 const char *line = E_STARTPLAN_GUARD_LINE;

 if (!wpe_startplan_guarded(p))
  return;
 if (p->nleft > 0)
  line = E_STARTPLAN_GUARD_SOME_LINE;
 e_startplan_line_add(l, "%s", line);
}

/**
 * e_startplan_lines_env - Each variable the plan adds to the child's
 * environment, in a line of its own, so the user reads it before he answers.
 * @l: the lines; @p: the plan.
 */
static void e_startplan_lines_env(e_startplan_lines *l, const WpeStartPlan *p)
{
 int i;

 for (i = 0; i < wpe_startplan_env_count(p); i++)
  e_startplan_line_add(l, E_STARTPLAN_ENV_FMT,
                       wpe_startplan_env_at(p, i));
}

/**
 * e_startplan_honest_line - What the box says a start runs of the folder's
 * own: its Makefile for Execute Make, its program for every other.
 * @p: the plan.
 */
static const char *e_startplan_honest_line(const WpeStartPlan *p)
{
 if (p->kind == WPE_START_MAKE)
  return(E_STARTPLAN_HONEST_MAKE);
 return(E_STARTPLAN_HONEST);
}

/**
 * e_startplan_line_chose - Say which keys of the folder's file chose the
 * program.
 * @l: the lines; @p: the plan.
 *
 * The program lies inside the folder, so it is the keys that tell the user
 * why he is asked: "Program chosen by ./xwperc: CompilerSwitch = 1".
 */
static void e_startplan_line_chose(e_startplan_lines *l, const WpeStartPlan *p)
{
 const char *file = E_STARTCMD_XWPERC;

 if (p->file)
  file = p->file;
 e_startplan_line_add(l, E_STARTPLAN_CHOSE_FMT, file, p->chose);
}

/**
 * e_startplan_lines_of - Everything the box says about a plan below its command.
 * @l: receives the lines; @p: the plan, judged.
 *
 * The values a folder set and where they came from, what the start writes
 * and reads outside the folder, what it will not remove, how many of the
 * folder's own files it builds, the files the tool runs from the folder at
 * its start and what the editor then writes to it: the user sees the whole
 * start, not only the program's name.
 */
static void e_startplan_lines_of(e_startplan_lines *l, const WpeStartPlan *p)
{
 int outside, dropped, inside;

 e_startplan_lines_values(l, p);
 e_startplan_lines_outside(l, p, WPE_PATH_WRITE, E_STARTPLAN_WRITES);
 e_startplan_lines_outside(l, p, WPE_PATH_INPUT, E_STARTPLAN_READS);
 e_startplan_lines_dropped(l, p);
 wpe_startplan_counts(p, &outside, &dropped, &inside);
 if (inside > 0 && p->file)
  e_startplan_line_add(l, E_STARTPLAN_INSIDE_FMT, inside, p->file);
 e_startplan_lines_debugs(l, p);
 e_startplan_lines_env(l, p);
 e_startplan_lines_guard(l, p);
 e_startplan_lines_runs(l, p);
 e_startplan_lines_input(l, p);
 if (p->runs_code)
  e_startplan_line_add(l, "%s", p->runs_code);
 if (p->chose)
  e_startplan_line_chose(l, p);
 if (p->honest)
  e_startplan_line_add(l, "%s", e_startplan_honest_line(p));
}

/**
 * e_startplan_cmd_of - The P0b view of a plan, for the status lines.
 * @c: filled in; @p: the plan; @show: what the site says about it;
 * @key: the plan's key.
 */
static void e_startplan_cmd_of(E_STARTCMD *c, const WpeStartPlan *p,
                               const E_STARTPLAN_SHOW *show, const char *key)
{
 c->folder = p->folder;
 c->source = p->file ? p->file : "";
 c->who = show->who;
 c->key = key;
 c->what = show->what;
 c->text = show->shown;
 c->own = show->own;
}

/**
 * e_startplan_ask - Show a plan and ask whether to run it.
 * @f: the window; @p: the plan, judged; @show: its command and the user's
 * own; @key: the plan's key; @heading: the sentence above the command, or
 * NULL for "<who> sets the <what> to:".
 * Return: WPE_STARTCMD_RUN, WPE_STARTCMD_USE_OWN or WPE_STARTCMD_CANCEL.
 */
static int e_startplan_ask(FENSTER *f, WpeStartPlan *p, const E_STARTPLAN_SHOW *show,
                           const char *key, const char *heading)
{
 e_startplan_lines l = { NULL, 0, 0 };
 e_startcmd_view v;
 char head[E_STARTCMD_LINE_MAX], reason[E_STARTCMD_LINE_MAX];
 const char *why = p->load_refused;
 int ret;

 e_startplan_lines_of(&l, p);
 reason[0] = '\0';
 if (!why && l.lost)
  why = E_STARTPLAN_LINE_LOST;
 if (why)
 {
  WPE_FMT_SHOWN(reason, E_STARTPLAN_NO_RUN_IT_FMT, why);
  wpe_ui_trace("startplan line %s", reason);
 }
 if (heading)
  snprintf(head, sizeof head, "%s", heading);
 else
  snprintf(head, sizeof head, E_STARTCMD_HEAD_FMT, show->who, show->what);
 memset(&v, 0, sizeof v);
 v.source = p->file ? p->file : "";
 v.head = head;
 v.text = show->shown;
 v.own = show->own;
 v.folder = p->folder ? p->folder : "";
 v.key = key;
 v.extra = l.line;
 v.nextra = l.n;
 v.offer_mine = wpe_startplan_own_usable(p);
 v.withhold_run = wpe_startplan_reads_too_long(p) || l.lost;
 v.reason = reason;
 ret = e_startcmd_show(f, &v);
 e_startplan_lines_free(&l);
 return(ret);
}

/**
 * e_startplan_say_refused - A plan a rule refused: nothing runs, and why.
 */
static void e_startplan_say_refused(FENSTER *f, const WpeStartPlan *p,
                                    const E_STARTPLAN_SHOW *show)
{
 char line[E_STARTCMD_STATUS_MAX];
 const char *file = "", *why = "";

 if (p->file)
  file = p->file;
 if (p->refused)
  why = p->refused;
 snprintf(line, sizeof line, E_STARTPLAN_REFUSED_FMT, file, show->what, why);
 e_startcmd_say(f, line);
}

/* The most plans one build's command asks about ahead: a folder's debugger and,
   after "Use mine", the user's own. */
#define E_STARTPLAN_AHEAD_MAX 4

/* An answer given ahead of a build that could not be kept in the store. */
typedef struct
{
 char *folder, *key, *text;
 int   verdict;               /* WPE_PLAN_RUN or WPE_PLAN_USE_OWN */
} EStartAhead;
static EStartAhead e_startplan_given[E_STARTPLAN_AHEAD_MAX];
static int e_startplan_nahead;
static int e_startplan_asks_ahead;

/** e_startplan_ahead_free - Free one answer. */
static void e_startplan_ahead_free(EStartAhead *a)
{
 free(a->folder);
 free(a->key);
 free(a->text);
 memset(a, 0, sizeof *a);
}

/**
 * e_startplan_ahead_forget - A build begins: no answer of an earlier one counts.
 */
void e_startplan_ahead_forget(void)
{
 while (e_startplan_nahead > 0)
  e_startplan_ahead_free(&e_startplan_given[--e_startplan_nahead]);
}

/**
 * e_startplan_ahead - Is a build's command asking now for what it starts later?
 * @on: 1 before it asks, 0 after.
 *
 * What the user gets: an answer the store cannot keep (a full disk, a state
 * folder he may not write) is kept for this one build, so its end does not ask
 * him the same thing again.
 */
void e_startplan_ahead(int on)
{
 e_startplan_asks_ahead = on;
}

/**
 * e_startplan_ahead_keep - Keep an answer the store did not take, for this build.
 * @p: the plan, its verdict set; @key: its key.
 */
static void e_startplan_ahead_keep(WpeStartPlan *p, const char *key)
{
 const char *text = wpe_startplan_text(p);
 EStartAhead *a;

 if (!e_startplan_asks_ahead || e_startplan_nahead >= E_STARTPLAN_AHEAD_MAX || !p->folder || !text)
  return;
 a = &e_startplan_given[e_startplan_nahead];
 a->folder = strdup(p->folder);
 a->key = strdup(key);
 a->text = strdup(text);
 a->verdict = p->verdict;
 if (!a->folder || !a->key || !a->text)
 {
  e_startplan_ahead_free(a);         /* no memory: the end of the build asks again */
  return;
 }
 e_startplan_nahead++;
 wpe_ui_trace("startcmd kept for this build %s", key);
}

/**
 * e_startplan_ahead_verdict - The answer he gave to this very plan ahead of its build.
 * @p: the plan, judged; @key: its key.
 * Return: WPE_PLAN_RUN or WPE_PLAN_USE_OWN, or WPE_PLAN_ASK when he gave none.
 */
static int e_startplan_ahead_verdict(WpeStartPlan *p, const char *key)
{
 const char *text = wpe_startplan_text(p);
 int i;

 for (i = 0; i < e_startplan_nahead && p->folder && text; i++)
 {
  const EStartAhead *a = &e_startplan_given[i];

  if (strcmp(a->folder, p->folder) == 0 && strcmp(a->key, key) == 0 && strcmp(a->text, text) == 0)
   return(a->verdict);
 }
 return(WPE_PLAN_ASK);
}

/**
 * e_startplan_approve - Judge the plan of a user action, and ask when a
 * folder decided something the user has not seen.
 * @f: the window the key was pressed in; @plan: the action's plan, whole;
 * @show: the folder's command line and the user's own, as the box shows them.
 *
 * Called once per action (F9, Alt-C, a project build) before its first
 * child starts.  A plan in which no folder chose anything runs; the user's
 * own plan, or one he said yes to in this folder, runs; one he answered
 * "Use mine" for starts his own; any other is shown, with every value a
 * folder file set, every path it puts outside the folder and every removal
 * that will not be done, and the answer is kept for that folder and that
 * very plan.  A plan a rule refused runs nothing.
 * Return: WPE_STARTCMD_RUN, WPE_STARTCMD_USE_OWN or WPE_STARTCMD_CANCEL;
 * the plan's verdict says the same for wpe_startplan_start.
 */
int e_startplan_approve(FENSTER *f, struct WpeStartPlan *plan, const E_STARTPLAN_SHOW *show)
{
 return(e_startplan_approve_headed(f, plan, show, NULL));
}

/**
 * e_startplan_approve_headed - e_startplan_approve, with the box's own
 * sentence above the command.
 * @f/@plan/@show: as e_startplan_approve; @heading: the sentence ("Opening
 * this file starts its language server:"), or NULL for "<who> sets the
 * <what> to:", which fits a value a folder file set.
 * Return: as e_startplan_approve.
 */
int e_startplan_approve_headed(FENSTER *f, struct WpeStartPlan *plan,
                               const E_STARTPLAN_SHOW *show, const char *heading)
{
 char key[WPE_STARTPLAN_KEY_MAX];
 E_STARTCMD c;
 int verdict, kept;

 if (!plan || !show || wpe_startplan_key(plan, key, sizeof key) < 0)
  return(WPE_STARTCMD_CANCEL);
 verdict = wpe_startplan_judge(plan);
 e_startplan_cmd_of(&c, plan, show, key);
 if (verdict == WPE_PLAN_REFUSED)
 {
  e_startplan_say_refused(f, plan, show);
  return(WPE_STARTCMD_CANCEL);
 }
 if (verdict == WPE_PLAN_CLEAN)
  return(WPE_STARTCMD_RUN);
 if (verdict == WPE_PLAN_ASK)
 {
  verdict = e_startplan_ahead_verdict(plan, key);
  plan->verdict = verdict;
 }
 if (verdict == WPE_PLAN_RUN)
 {
  wpe_ui_trace("startcmd run %s", key);
  return(WPE_STARTCMD_RUN);
 }
 if (verdict == WPE_PLAN_USE_OWN)
 {
  wpe_ui_trace("startcmd remembered %s own", key);
  e_startcmd_say_answer(f, &c, WPE_STARTCMD_USE_OWN, 1);
  return(WPE_STARTCMD_USE_OWN);
 }
 if (e_startcmd_unasked(f, show->shown))
 {
  wpe_ui_trace("startcmd unasked %s", key);
  plan->verdict = WPE_PLAN_CANCEL;
  return(WPE_STARTCMD_CANCEL);
 }
 e_startcmd_say_store_bad(f);
 verdict = e_startplan_ask(f, plan, show, key, heading);
 wpe_ui_trace("startcmd answer %s %s", key, e_startcmd_answer_word(verdict));
 if (verdict == WPE_STARTCMD_CANCEL)
 {
  plan->verdict = WPE_PLAN_CANCEL;
  e_startcmd_say_answer(f, &c, verdict, 0);
  return(verdict);
 }
 if (verdict == WPE_STARTCMD_RUN)
  plan->verdict = WPE_PLAN_RUN;
 else
  plan->verdict = WPE_PLAN_USE_OWN;
 kept = wpe_startplan_remember(plan, plan->verdict) == 0;
 if (!kept)
  e_startplan_ahead_keep(plan, key);
 e_startcmd_say_answer(f, &c, verdict, kept);
 return(verdict);
}

/**
 * e_startplan_say_not_removed - Say that a build output outside the folder
 * was left in place.
 * @f: the window; @plan: the plan; @path: the output, as the build names it.
 *
 * The original removed a stale object wherever Exedir pointed before it
 * compiled; a removal outside the folder is no longer done, and the status
 * row says so instead of leaving the user to wonder.
 */
void e_startplan_say_not_removed(FENSTER *f, struct WpeStartPlan *plan, const char *path)
{
 char line[E_STARTCMD_STATUS_MAX];
 const char *shown = path;
 int i;

 for (i = 0; plan && i < plan->npath; i++)
  if (plan->path[i].role == WPE_PATH_REMOVE && strcmp(plan->path[i].path, path) == 0)
   shown = plan->path[i].resolved;
 snprintf(line, sizeof line, E_STARTPLAN_DROPPED_FMT, shown);
 e_startcmd_say(f, line);
}

/**
 * e_build_record_text - The sentence about a build record that failed.
 * @what: E_BUILT_NOT_READ or E_BUILT_NOT_SAVED.
 */
const char *e_build_record_text(int what)
{
 static const char not_read[] = "build record not read: the next F9 builds everything again";
 static const char not_saved[] = "build record not saved: the next F9 builds everything again";

 return(what == E_BUILT_NOT_READ ? not_read : not_saved);
}

/**
 * e_build_record_say - Say once that the record of what was built could not
 * be read or written.
 * @f: the window; @what: E_BUILT_NOT_READ or E_BUILT_NOT_SAVED.
 *
 * Without the record nothing counts as built here, so every F9 builds; the
 * build itself works.  The count takes the status row when the build ends,
 * so Messages says it too (e_build_say_record).
 */
void e_build_record_say(FENSTER *f, int what)
{
 /* Each failure is said once a session. */
 static const WpeRowKey build = { "F9", F9, 0 };
 static int said[E_BUILT_NOT_SAVED + 1];

 if (what < E_BUILT_NOT_READ || what > E_BUILT_NOT_SAVED || said[what])
  return;
 said[what] = 1;
 e_row_keys(e_build_record_text(what), &build, 1);
 e_startcmd_say(f, e_build_record_text(what));
}

/** What the layout walk names when a window's view cannot be made again. */
#define E_FIRSTL_NO_MEMORY "a window's view"

/**
 * e_firstl - First opening of a window: make its view and frame.
 * @f: the window.
 * @sw: the view kind of e_ed_kst.
 *
 * When there is no memory for the view the user is told at once, unless this
 * runs inside the layout walk after a resize (the desk repaint calls it for
 * every window): the walk reads no key, so the sentence is noted and the key
 * reader says it at its next top.
 */
void e_firstl(FENSTER *f, int sw)
{
 /* Pass the window's existing view (f->pic) into e_ed_kst: when it is
    non-NULL (a repaint -- e.g. e_rep_win_tree during a debug step)
    e_change_pic closes it before opening the new one. Discarding it here
    (f->pic = NULL) leaked a full-screen backing buffer (~19 KB) on every
    repaint -- the 24-year "debugging leaks memory" bug, since a debug step
    repaints the whole window tree repeatedly. New windows initialise
    f->pic = NULL at creation, so the close is skipped for them. */
 f->pic = e_ed_kst(f, f->pic, sw);
 if (f->pic == NULL && !wpe_layout_note_no_memory(E_FIRSTL_NO_MEMORY))
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
}

/**
 * e_pr_bom_mark - Paint the frame cell that says the window's file starts
 * with a byte order mark: B beside the line-ending letter, the frame's line
 * when the file has none (e_eol_bom_letter).
 * @f: the active window; @b: its text, or NULL.
 */
static void e_pr_bom_mark(FENSTER *f, const BUFFER *b)
{
 int mark = 0;

 if (b != NULL)
  mark = e_eol_bom_letter(b);
 if (mark != 0)
  e_pr_char(f->a.x + E_EOL_BOM_COL, f->e.y, mark, f->fb->es.fb);
 else
  e_pr_char(f->a.x + E_EOL_BOM_COL, f->e.y, RD5, f->fb->er.fb);
}

/*         Writing of the file type    */
int e_pr_filetype(FENSTER *f)
{
 int frb = f->fb->es.fb;
 BUFFER *b = e_window_text(f);
 int letter = E_EOL_LETTER_LF;

 if (b != NULL)
  letter = e_eol_frame_letter(b);
 e_pr_char(f->a.x+E_EOL_LETTER_COL, f->e.y, letter, frb);
 e_pr_bom_mark(f, b);
 if (f->ins == 0 || f->ins == 2)
  e_pr_char(f->a.x+16, f->e.y, 'O', frb);
 else if (f->ins == 8)
  e_pr_char(f->a.x+16, f->e.y, 'R', frb);
 else
  e_pr_char(f->a.x+16, f->e.y, 'I', frb);
 if (f->ins > 1)
  e_pr_char(f->a.x+17, f->e.y, 'S', frb);
 else
  e_pr_char(f->a.x+17, f->e.y, 'L', frb);
 return(0);
}

/**
 * e_window_eol_toggle - File > Line Breaks and a click on the frame letter:
 * give the window's file the other line-ending style.
 * @f: the window.
 *
 * The style is the line-ending owner's; this is the window's part: a window
 * that is not a text file, or is closed to changes, keeps its style (a closed
 * window says why), and the frame shows the new letter and the modified star
 * at once, so the user sees what the next Save will write.  The text is drawn
 * again too: the ^M a line ended with goes when its CR becomes part of the break.
 * Return: 0, as a menu command does.
 */
int e_window_eol_toggle(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 if (b == NULL || wpe_window_refuses_edit(f))
  return(0);
 if (e_eol_change(b, e_eol_other(b)))
 {
  e_schirm(f, 1);
  e_pr_filetype(f);
  e_zlsplt(f);
 }
 return(0);
}

/**
 * e_window_bom_toggle - File > UTF-8 BOM: give the window's file the byte
 * order mark, or take it away.
 * @f: the window.
 *
 * What the user gets: as in other editors' "Save with Encoding", a file can
 * lose the signature a tool does not want, or get the one a Windows tool
 * needs.  A window that is not a text file, or is closed to changes, keeps
 * its mark (a closed window says why); the frame shows the B and the
 * modified star at once.
 * Return: 0, as a menu command does.
 */
int e_window_bom_toggle(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 if (b == NULL || wpe_window_refuses_edit(f))
  return(0);
 e_eol_bom_toggle(b);
 e_pr_filetype(f);
 e_zlsplt(f);
 return(0);
}

/**
 * e_view_refused_by_test - Does a test ask this view to be refused?
 *
 * Only with the test guard and XWPE_TEST_FAULT=view-in-walk:N: the Nth view
 * made while the layout walk runs is refused, as when no memory is there, so
 * a row can show that the walk says so after it, not inside it.
 */
static int e_view_refused_by_test(void)
{
 static int views_in_walk;
 int nth = wpe_test_fault_count(WPE_TEST_FAULT_VIEW_IN_WALK);

 if (nth == 0 || !wpe_layout_walk_running())
  return 0;
 views_in_walk++;
 return views_in_walk == nth;
}

/*   open section of screen and save background  */
PIC *e_open_view(int xa, int ya, int xe, int ye, int col, int sw)
{
 PIC *pic;
 int i, j;
 int w = xe - xa + 1;
 int h = ye - ya + 1;

 if (e_view_refused_by_test())
  return(NULL);
 pic = MALLOC(sizeof(PIC));
 if (pic == NULL) return(NULL);
 wpe_layout_frame_outside(xa, ya, xe, ye, sw);
 pic->a.x = xa;
 pic->a.y = ya;
 pic->e.x = xe;
 pic->e.y = ye;
 pic->generation = wpe_layout_generation();

 /* Save schirm content behind this popup using calloc'd SCREENCELL array.
    This is the same approach as the original code but with proper
    initialisation (calloc) to prevent uninitialised data issues. */
 pic->buf = NULL;
 
 if (sw != 0)
 {
  SCREENCELL *buf = wpe_grid_save_rect(xa, ya, xe, ye);
  if (buf == NULL) { FREE(pic); return(NULL); }
  pic->buf = (WINDOW *)buf;
 }

 if (sw < 2)
 {
  for (j = ya; j <= ye; ++j)
   for (i = xa; i <= xe; ++i)
    e_pr_char(i, j, ' ', col);
 }

#ifndef NO_XWINDOWS
 if (WpeIsXwin()) (*e_u_setlastpic)(pic);
#endif
 return(pic);
}

/**
 * e_close_view - Close a screen section and put its background back.
 * @pic: the view e_open_view made.
 * @sw: 0 to just free it; non-zero to restore the saved background.
 *
 * A background saved before the screen took its present size describes a
 * screen that is gone: put back, it would paint the old status row or old
 * text over the new desk.  So it is restored only when it was saved at the
 * current size (see wpe_layout_generation); otherwise the view is freed as
 * with @sw == 0 and the trace says so.  This is why a command that holds
 * the screen across a resize leaves the editor whole afterwards.
 */
int e_close_view(PIC *pic, int sw)
{
 int i, j;
 int answer = sw;
#ifndef NO_XWINDOWS
 if (WpeIsXwin()) (*e_u_setlastpic)(NULL);
#endif
 if (pic == NULL) return(-1);
 if (sw != 0 && pic->generation != wpe_layout_generation())
 {
  wpe_ui_trace("layout dropped a stale background %d,%d-%d,%d",
               pic->a.x, pic->a.y, pic->e.x, pic->e.y);
  sw = 0;
 }

 if (sw != 0 && pic->buf)
 {
  wpe_grid_restore_rect((SCREENCELL *)pic->buf, pic->a.x, pic->a.y,
                        pic->e.x, pic->e.y);
 }
 else if (sw != 0)
 {
  int ey = pic->e.y < MAXSLNS ? pic->e.y : MAXSLNS - 1;
  int ex = pic->e.x < MAXSCOL ? pic->e.x : MAXSCOL - 1;
  for (j = pic->a.y; j <= ey; ++j)
   for (i = pic->a.x; i <= ex; ++i)
    e_pr_char(i, j, ' ', 0);
 }

 { int ixe = pic->e.x < MAXSCOL - 1 ? pic->e.x : MAXSCOL - 1;
   int iye = pic->e.y < MAXSLNS - 1 ? pic->e.y : MAXSLNS - 1;
   e_invalidate_area(pic->a.x, pic->a.y, ixe, iye);
 }

 /* Always free the view: e_open_view() always allocates the PIC struct (and
    its saved-background buffer when sw != 0). The old `sw < 2` guard left the
    PIC + buffer allocated for sw == 2 callers (e_change_pic's repaint path,
    option-dialog probes), leaking a backing buffer on every window-tree
    repaint -- the bulk of the "debugging leaks memory" bug, since a debug
    step repaints repeatedly. No caller reads the PIC after closing it (they
    set it to NULL or let a local go out of scope). */
 if (pic->buf) free((SCREENCELL *)pic->buf);
 pic->buf = NULL;
 FREE(pic);

 e_refresh();
 return(answer);
}

/** Free a window's off-screen backing view and clear the caller's pointer.
 *
 *  Usability note: the window-arrangement commands (Window > Cascade,
 *  Window > Tile) and Alt-<n> window switching drop every window's
 *  saved-background view and then repaint the whole tree from scratch. The
 *  repaint (e_firstl -> e_change_pic) re-opens a fresh view for each window,
 *  so the old one has to be released first. Always NULLing the pointer here
 *  is what keeps that safe: e_change_pic only closes a non-NULL pic, so a
 *  dangling pointer would be freed a second time and abort the program with
 *  "free(): invalid pointer". Routing every such release through this one
 *  function makes that entire class of double-free impossible by
 *  construction -- callers can no longer forget the "= NULL". */
void e_free_view(PIC **pp)
{
 PIC *pic = *pp;
 if (pic == NULL) return;
 if (pic->buf) free((SCREENCELL *)pic->buf);
 FREE(pic);
 *pp = NULL;
}

/* e_win_backs_file - True only when the window's title names a real file on
   disk -- the one thing the read-only padlock should mark.  The synthetic
   tool/output panes (Messages, Watches, Stack, "Metals Doctor", and any other
   e_d_p_named output window, which sets the flag when it creates one) carry
   the read-only flag (WPE_INS_READONLY) to mean "not editable", but they back
   no file -- so checking the file exists keeps the
   padlock honest without enumerating every pane name (a new pane would
   otherwise sprout a spurious lock, as "Metals Doctor" did).  A locked library
   source (.metals/readonly, /usr/include header, a 0444 file) DOES exist, so it
   still earns its lock.  (Help is excluded separately by its DTMD_HELP.) */
static int e_win_backs_file(FENSTER *f)
{
 char *full;
 int ok;

 if (!f->datnam || !f->datnam[0])
  return(0);
 full = e_mkfilename(f->dirct, f->datnam);
 ok = (full && access(full, F_OK) == 0);
 if (full)
  FREE(full);
 return(ok);
}

/* Title-bar markers (Unicode; wpe_chrome_ascii has the ASCII stand-ins).  The
   tool marker is a BMP, width-1, monochrome glyph on purpose: a wrench/tool
   emoji (0x1F527) is a wide colour SMP glyph that renders blank on some
   terminals (kitty) and tiny/misaligned in the Xft cell, whereas U+2699 paints
   crisply from the normal monospace font everywhere. */
#define WIN_GLYPH_LOCK 0x1F512   /* padlock: a locked file you cannot edit; the  */
                                 /* graphical backends draw this as a vector --  */
                                 /* keep in sync with WR_GLYPH_LOCK (we_render.h) */
#define WIN_GLYPH_TOOL 0x2699    /* gear: a tool/output pane, not a document     */

/* The editability nature of a text window, which decides its title-bar marker. */
typedef enum { WIN_DOCUMENT, WIN_LOCKED_FILE, WIN_TOOL_PANE, WIN_PIPE } e_win_kind;

/* e_win_kind_of - Classify a text window for its title-bar marker:
     WIN_LOCKED_FILE  a read-only file on disk (0444, an extracted library
                      source) -- gets the padlock and a dimmed name ("you would
                      edit this file, but it is locked").
     WIN_TOOL_PANE    a synthetic tool/output pane (Messages, Watches, Stack,
                      "Metals Doctor", ...: ins == 8 but backing no file) -- gets
                      the gear ("a tool pane, not your document").  NOT dimmed
                      and NOT "read-only": Messages also carries a running
                      program's stdin.
     WIN_PIPE         text that came from a pipe -- no padlock, even while
                      the pipe is being read and the window is read-only;
                      its frame says where the text came from instead.
     WIN_DOCUMENT     a normal editable document (or Help) -- no marker. */
static e_win_kind e_win_kind_of(FENSTER *f)
{
 if (wpe_write_window_is_from_pipe(f))
  return(WIN_PIPE);
 if (f->ins != 8 || f->dtmd == DTMD_HELP)
  return(WIN_DOCUMENT);
 if (f->ed && f == f->ed->f[0])   /* the clipboard / Show Buffer viewer: */
  return(WIN_LOCKED_FILE);        /* read-only, so it wears the padlock */
 if (e_win_backs_file(f))
  return(WIN_LOCKED_FILE);
 if (f->datnam && f->datnam[0])
  return(WIN_TOOL_PANE);
 return(WIN_DOCUMENT);
}

/** The words a window from a pipe wears after its name, one per WpePipeMark. */
#define WIN_PIPE_MARK_DONE    " [pipe]"
#define WIN_PIPE_MARK_READING " [pipe reading]"
#define WIN_PIPE_MARK_CUT     " [pipe cut]"

/**
 * e_win_pipe_mark_words - The words a window from a pipe shows after its name.
 * @f: the window.
 * Return: " [pipe]", " [pipe reading]" or " [pipe cut]".
 */
static const char *e_win_pipe_mark_words(const FENSTER *f)
{
 switch (wpe_write_window_pipe_mark(f))
 {
  case WPE_PIPE_MARK_READING:
   return(WIN_PIPE_MARK_READING);
  case WPE_PIPE_MARK_CUT:
   return(WIN_PIPE_MARK_CUT);
  default:
   return(WIN_PIPE_MARK_DONE);
 }
}

/**
 * e_win_title_mark - The words a window's title bar shows after its name.
 * @f: the window.
 * Return: " [pipe reading]" while the writer of a pipe window is still
 * sending, " [pipe]" when all of it is here, " [pipe cut]" when the text
 * stops before the writer did; "" for every other window.
 *
 * What the user sees: the mark is painted only: the window's own name never
 * contains it, so opening the same name again still finds the window.
 */
static const char *e_win_title_mark(FENSTER *f)
{
 if (e_win_kind_of(f) != WIN_PIPE)
  return("");
 return(e_win_pipe_mark_words(f));
}

/**
 * e_win_twin_tail - How many trailing folders of a window's path tell it
 * from the other windows that hold a file of the same name.
 * @f: the window; @path: its whole path.
 * Return: 1 or 0 when no other window shares its file name; else the
 * trailing segments of @path up to the first that differs from the nearest
 * twin's, so the title can keep them.
 *
 * What the user gets: two windows of main.c from different folders do not
 * both read .../main.c; each keeps the folder that sets it apart.
 */
static int e_win_twin_tail(const FENSTER *f, const char *path)
{
 const char *name = e_window_file_name(f);
 const FENSTER *twin;
 char other[WPE_PATH_SIZE * 2];
 int at = 0, apart, most = 0;

 if (name == NULL)
  return(0);
 while ((twin = e_window_next_twin(f->ed, f, name, &at)) != NULL)
 {
  if (WPE_FMT_WHOLE(other, "%s%s", twin->dirct, e_window_title_text(twin)) != WPE_FMT_OK)
   continue;
  apart = wpe_fit_tail_apart(path, other);
  if (apart > most)
   most = apart;
 }
 return(most);
}

/* What the paint owner names the redraw of the desk for a twin's title. */
#define TWIN_TITLES_WHAT "twin titles"

/**
 * e_win_twin_titles_replay - Draw every window again, in stacking order.
 * @data: the desk.
 */
static void e_win_twin_titles_replay(void *data)
{
 e_rep_win_tree((ECNT *)data);
}

/**
 * e_win_twin_titles_redraw - Redraw the desk when a window that holds a file
 * of @name came or went.
 * @f: the window that opened, or that is closing and already off the stack;
 * @name: the name of its file, or NULL when it holds none.
 *
 * What the user gets: a title keeps the folder that tells its file from
 * another open file of the same name (e_win_twin_tail).  When that other
 * window opens or closes, the title changes at once, also on a window that
 * is neither the new one nor the one on top, instead of when that window is
 * next drawn for some other reason.  The windows are drawn again in their
 * stacking order, so one under another is never painted over it, and
 * through the paint owner, so a window a callback opens does not draw over a
 * box the user has open.
 */
void e_win_twin_titles_redraw(FENSTER *f, const char *name)
{
 int at = 0;

 if (f == NULL || f->ed == NULL || name == NULL)
  return;
 if (e_window_next_twin(f->ed, f, name, &at) != NULL)
  (void)wpe_paint_show(e_win_twin_titles_replay, f->ed, TWIN_TITLES_WHAT);
}

/**
 * e_win_whole_path - The path of a window's file, folder and name.
 * @f: the window; @path/@n: the storage.
 */
static void e_win_whole_path(const FENSTER *f, char *path, size_t n)
{
 if (wpe_fmt_whole(path, n, "%s%s", f->dirct, e_window_title_text(f)) != WPE_FMT_OK)
  path[0] = '\0';
}

/**
 * e_ed_rahmen_listed - Draw the frame of a window that holds no text, with
 * its title in the top row.
 * @f: the File Manager, a list window or a dropdown; @sw: as e_ed_rahmen.
 *
 * What the user sees: the window's own words in its top bar, and none when
 * it has none.  The title goes to the frame as the owner's text handed
 * straight in; a dropdown takes the frame colours of an open box.
 */
static void e_ed_rahmen_listed(FENSTER *f, int sw)
{
 int frame, shadow;

 if (f->dtmd == DTMD_FILEDROPDOWN)
 {
  frame = f->fb->er.fb;
  shadow = f->fb->es.fb;
 }
 else
 {
  frame = f->fb->nr.fb;
  shadow = f->fb->ne.fb;
 }
 if (e_window_title_text(f)[0])
  e_frame_draw(f->a.x, f->a.y, f->e.x, f->e.y, (char *)e_window_title_text(f),
    sw, frame, shadow, f->winnum >= 0);
 else
  e_frame_draw(f->a.x, f->a.y, f->e.x, f->e.y, NULL, sw, frame, shadow,
    f->winnum >= 0);
}

/**
 * e_header_fit_path - Fit the title of an editor window, a path, into the
 * room its frame has.
 * @header: a heap text, handed over; @f: the window.
 *
 * What the user gets: a path too long for its window keeps its file name and
 * the folders next to it, with ... for the folders left out and ~ for the
 * home folder, instead of losing the name at its end.  The pipe mark after
 * it stays whole, and a window of a file that another window shares the name
 * of keeps the folder that sets the two apart.
 * Return: the fitted heap text (the old one is freed), or @header itself when
 * there is no room for a title or no memory.
 */
static char *e_header_fit_path(char *header, FENSTER *f)
{
 int room = e_frame_title_room(f->a.x, f->e.x, f->winnum >= 0);
 char whole[WPE_PATH_SIZE * 2];
 WpeFitPart parts[TITLE_PARTS];
 size_t size;
 char *fitted;

 if (header == NULL || room < FRAME_TITLE_MIN_ROOM)
  return(header);
 size = WPE_FIT_SIZE(room);
 fitted = (char *)WpeMalloc(size);
 if (fitted == NULL)
  return(header);
 e_win_whole_path(f, whole, sizeof whole);
 parts[0].text = header;
 parts[0].how = WPE_FIT_PATH;
 parts[0].keep_tail = e_win_twin_tail(f, whole);
 parts[1].text = e_win_title_mark(f);
 parts[1].how = WPE_FIT_KEEP;
 parts[1].keep_tail = 0;
 (void)wpe_fit_line(fitted, size, room, parts, TITLE_PARTS);
 WpeFree(header);
 return(fitted);
}

/*    Frame for edit window   */
void e_ed_rahmen(FENSTER *f, int sw)
{
 extern char *e_hlp;
 extern int nblst;
 extern WOPT *blst;
 char *header = NULL;

 if (!DTMD_ISTEXT(f->dtmd))
 {
  e_ed_rahmen_listed(f, sw);
  if (f->winnum < 10 && f->winnum >= 0)
   e_pr_char(f->e.x-7, f->a.y, '0' + f->winnum, f->fb->nr.fb);
  else if (f->winnum >= 0)
   e_pr_char(f->e.x-7, f->a.y, 'A' - 10 + f->winnum, f->fb->nr.fb);
  if (sw > 0 && (f->dtmd == DTMD_FILEMANAGER || f->dtmd == DTMD_DATA))
  {
   /* Modal pickers (project list, open-project, add-to-project) have no
      maximize/close button. */
   if (f->dtmd == DTMD_DATA ||
       (f->dtmd == DTMD_FILEMANAGER &&
        (e_window_files(f)->prj_sel || e_window_files(f)->sw == 5)))
    e_clear_titlebar_buttons(f);
   else
    /* File-manager dialogs (Open / Save As / search) are fixed-size: a close
       box only, no maximize, like a Borland TDialog. */
    e_draw_dialog_close_button(f);
   e_row_bar_take(f);
   e_hlp = f->hlp_str;
   e_pr_uul(f->fb);
  }
  return;
 }
 if (f->datnam[0])
 {
  if (strcmp(f->dirct, f->ed->dirct) == 0 ||
    f->dtmd == DTMD_HELP || e_window_pane(f) == WPE_PANE_CLIPBOARD ||
    NUM_COLS_ON_SCREEN < 40)
  {
   header = (char *)WpeMalloc(strlen(f->datnam) + 1);
   strcpy(header, f->datnam);
  }
  else
  {
   header = (char *)WpeMalloc(strlen(f->dirct) + strlen(f->datnam) + 1);
   strcpy(header, f->dirct);
   strcat(header, f->datnam);
  }
 }
 {
  /* Mark a non-editable window at the left of its title bar (see e_win_kind_of):
     a locked file gets the padlock and a dimmed name; a tool/output pane gets
     the wrench. */
  e_win_kind kind = e_win_kind_of(f);
  if (kind == WIN_LOCKED_FILE)
   g_rahmen_hdr_frb = f->fb->es.fb;       /* dim the locked-file title */
  header = e_header_fit_path(header, f);
  e_frame_draw(f->a.x, f->a.y, f->e.x, f->e.y, header, sw, f->fb->er.fb,
    f->fb->es.fb, f->winnum >= 0);
  g_rahmen_hdr_frb = -1;
  if (f->e.x - f->a.x > 8)
  {
   /* The padlock / tool glyphs are wide emoji (wcwidth 2).  Draw them as a
      wide cell so the next title-frame character becomes their spacer instead
      of over-painting the glyph's right half (the "half padlock" under the
      Cairo/Pango renderers, which draw the emoji its true two cells wide). */
   int gl = (kind == WIN_LOCKED_FILE) ? WIN_GLYPH_LOCK
          : (kind == WIN_TOOL_PANE)   ? WIN_GLYPH_TOOL : 0;
   if (gl)
   {
    int cw = e_utf8_scalar_cols(gl);
    EUtf8Cluster glyph;
    wpe_cluster_of_scalar(&glyph, gl, cw > 0 ? cw : 1);
    e_put_cluster_cell(f->a.x + 2, f->a.y, &glyph, f->fb->er.fb, 1);
   }
  }
 }
 if (header)
  WpeFree(header);
 if (sw > 0)
 {
  e_mouse_bar(f->e.x, f->a.y+1, NUM_LINES_ON_SCREEN - 1, 0, f->fb->em.fb);
  e_mouse_bar(f->a.x+19, f->e.y, NUM_COLS_ON_SCREEN - 20, 1, f->fb->em.fb);
  e_draw_window_buttons(f);
  e_pr_filetype(f);
  e_zlsplt(f);
  e_lsp_bar_label(f);          /* name the LSP bar after the active server */
  e_row_bar_take(f);
  e_hlp = f->hlp_str;
  e_pr_uul(f->fb);
 }
 if (f->winnum < 10 && f->winnum >= 0)
  e_pr_char(f->e.x-7, f->a.y, '0' + f->winnum, f->fb->er.fb);
 else if (f->winnum >= 0)
  e_pr_char(f->e.x-7, f->a.y, 'A' - 10 + f->winnum, f->fb->er.fb);
}

static void e_restore_pic_to_schirm(PIC *pic)
{
 if (pic == NULL || pic->buf == NULL)
  return;
 wpe_grid_restore_rect((SCREENCELL *)pic->buf, pic->a.x, pic->a.y,
                       pic->e.x, pic->e.y);
}

static void e_render_window_content(FENSTER *f)
{
 int j;

 if (f->dtmd == DTMD_FILEMANAGER)
 {
  WpeDrawFileManager(f);
  return;
 }
 if (f->dtmd == DTMD_DATA)
 {
  e_data_schirm(f);
  return;
 }
 if (f->dtmd == DTMD_FILEDROPDOWN)
 {
  e_pr_file_window(e_window_list(f), 1, 0, f->fb->er.fb, f->fb->ez.fb,
    f->fb->frft.fb);
  return;
 }
 wpe_asktext_paint_begins(f);
 if (NUM_LINES_OFF_SCREEN_TOP < 0)
  NUM_LINES_OFF_SCREEN_TOP = 0;
#ifdef PROG
 if (f->c_sw)
  for (j = NUM_LINES_OFF_SCREEN_TOP;
       j < e_window_text(f)->mxlines && j < LINE_NUM_ON_SCREEN_BOTTOM; j++)
   e_pr_c_line(j, f);
 else
#endif
  for (j = NUM_LINES_OFF_SCREEN_TOP;
       j < e_window_text(f)->mxlines && j < LINE_NUM_ON_SCREEN_BOTTOM; j++)
   e_pr_line(j, f);
 for (; j < LINE_NUM_ON_SCREEN_BOTTOM; j++)
  e_blk(NUM_COLS_ON_SCREEN - 1, f->a.x + 1,
    j - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1, f->fb->et.fb);
}

void e_move_window_recompose(FENSTER *f)
{
 PIC *old_pic = f->pic;
 int oax, oay, oex, oey;

 if (old_pic == NULL)
  return;
 oax = old_pic->a.x;
 oay = old_pic->a.y;
 oex = old_pic->e.x;
 oey = old_pic->e.y;

 e_restore_pic_to_schirm(old_pic);
 e_refresh_area(oax, oay, oex - oax + 1, oey - oay + 1);

 if (old_pic->buf)
  free((SCREENCELL *)old_pic->buf);
 old_pic->buf = NULL;
 FREE(old_pic);

 f->pic = e_open_view(f->a.x, f->a.y, f->e.x, f->e.y, f->fb->er.fb, 2);
 if (f->pic == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);

 e_ed_rahmen(f, 0);
 e_render_window_content(f);
 e_refresh_area(f->a.x, f->a.y, f->e.x - f->a.x + 1, f->e.y - f->a.y + 1);
 e_cursor_pos_only(f);
 e_refresh();
}

/*   Output - screen content */
int e_schirm(FENSTER *f, int sw)
{
 int j;

 e_abs_refr();
 if (f->dtmd == DTMD_FILEMANAGER)
  return(WpeDrawFileManager(f));
 else if (f->dtmd == DTMD_DATA)
  return(e_data_schirm(f));
 else if (f->dtmd == DTMD_FILEDROPDOWN)
  return(e_pr_file_window(e_window_list(f), 1, sw, f->fb->er.fb, f->fb->ez.fb,
    f->fb->frft.fb));
#ifdef WPE_AI
 wpe_ai_pane_before_paint(f);   /* the AI pane's rows at its present width */
#endif
#ifdef PROG
 e_messages_before_paint(f);    /* and the editor's lines in Messages */
#endif
 wpe_asktext_paint_begins(f);
 if (NUM_LINES_OFF_SCREEN_TOP < 0)
  NUM_LINES_OFF_SCREEN_TOP = 0;

#ifdef PROG
 if (f->c_sw)
  for (j = NUM_LINES_OFF_SCREEN_TOP; j < e_window_text(f)->mxlines && j < LINE_NUM_ON_SCREEN_BOTTOM ; j++ )
   e_pr_c_line(j, f);
 else
#endif
  for (j = NUM_LINES_OFF_SCREEN_TOP; j < e_window_text(f)->mxlines && j < LINE_NUM_ON_SCREEN_BOTTOM ; j++ )
   e_pr_line(j, f);
 for (; j < LINE_NUM_ON_SCREEN_BOTTOM ; j++ )
  e_blk((NUM_COLS_ON_SCREEN - 1), f->a.x + 1, j - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1, f->fb->et.fb);
 wpe_chrome_text_painted(f);          /* the scroll bars stand beside what is painted */
 return(j);
}

/**
 * e_size_move - Move and size the window with the cursor keys until Enter
 * or Esc.
 * @f: the window.
 *
 * While the user moves the frame, a stop or program output that comes is
 * shown once the window has its new place, not drawn under the moving frame.
 * Return: the key that ended it.
 */
int e_size_move(FENSTER *f)
{
 int xa = f->a.x, ya = f->a.y, xe = f->e.x, ye = f->e.y;
 int c = 0, xmin = 26, ymin = 3;
 int style = wpe_binding_style(f->ed->edopt);
 int action;

 e_ed_rahmen(f, 0);
 if (f->dtmd == DTMD_FILEDROPDOWN)
  xmin = 15;
 else if (!DTMD_ISTEXT(f->dtmd))
  ymin = 9;
 for (;;)
 {
  c = wpe_paint_modal_getch();
  action = wpe_binding_action(c, style, WPE_CTX_MOVE_MODE);
  if (action == WPE_ACT_MOVE_ACCEPT || action == WPE_ACT_MOVE_CANCEL)
   break;
  switch (action)
  {
   case WPE_ACT_MOVE_LEFT:
    if (xa > 0) {  xa--; xe--;  }
    break;
   case WPE_ACT_MOVE_RIGHT:
    if (xe < MAXSCOL-1) {  xa++; xe++;  }
    break;
   case WPE_ACT_MOVE_UP:
    if (ya > 1) {  ya--; ye--;  }
    break;
   case WPE_ACT_MOVE_DOWN:
    if (ye < MAXSLNS-2) {  ya++; ye++;  }
    break;
   case WPE_ACT_NARROW_WINDOW:
    if ((xe - xa) > xmin) xe--;
    break;
   case WPE_ACT_WIDEN_WINDOW:
    if (xe < MAXSCOL-1) xe++;
    break;
   case WPE_ACT_SHORTEN_WINDOW:
    if ((ye - ya) > ymin) ye--;
    break;
   case WPE_ACT_LENGTHEN_WINDOW:
    if (ye < MAXSLNS-2) ye++;
    break;
  }
  if (xa != f->a.x || ya != f->a.y || xe != f->e.x || ye != f->e.y)
  {
   e_window_placed_by_user(f);
   f->a.x = xa;
   f->a.y = ya;
   f->e.x = xe;
   f->e.y = ye;
   f->pic = e_ed_kst(f, f->pic, 0);
   if (f->pic == NULL)  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
   if (f->dtmd == DTMD_FILEDROPDOWN)
   {
    FLWND *fw = e_window_list(f);
    fw->xa = f->a.x+1; fw->xe = f->e.x;
    fw->ya = f->a.y+1; fw->ye = f->e.y;
   }
   e_cursor(f, 0);
   e_schirm(f, 0);
  }
 }
 /* Repaint the whole desktop, not just this window: moving/shrinking a window
    uncovers the area it vacated and any windows beneath it (e.g. the Messages
    and Watches windows during a debug session overlap).  Redrawing only this
    frame left stale borders and a half-erased neighbour. */
 e_repaint_desk_nopic(f);
 return(c);
}

/*       Standard Box                                  */
PIC *e_std_kst(int xa, int ya, int xe, int ye, const char *name, int sw, int fr,
  int ft, int fes)
{
 PIC *pic = e_open_view(xa, ya, xe, ye, ft, 1);
 if (pic == NULL) return (NULL);
 e_std_rahmen(xa, ya, xe, ye, name, sw, fr, fes);
 return(pic);
}

PIC *e_change_pic(int xa, int ya, int xe, int ye, PIC *pic, int sw, int frb)
{
   int i, j;
   int box = 2, ax, ay, ex, ey;
   PIC *newpic;
   if(sw<0) {  sw = -sw; box = 1;  }
   if (pic == NULL)
   {  newpic = e_open_view(xa, ya, xe, ye, frb, box);
      if (newpic == NULL) return (NULL);
   }
   else
   {  /* With ncurses panels, always close old and open new.
         The panel library handles background save/restore automatically. */
      e_close_view(pic, box);
      newpic = e_open_view(xa, ya, xe, ye, frb, box);
      if (newpic == NULL) return (NULL);
   }
#ifndef NO_XWINDOWS
   if (WpeIsXwin()) (*e_u_setlastpic)(newpic);
#endif
   return(newpic);
}

PIC *e_ed_kst(FENSTER *f, PIC *pic, int sw)
{
   PIC *newpic = e_change_pic(f->a.x, f->a.y, f->e.x,
				f->e.y, pic, sw, f->fb->er.fb);
   e_ed_rahmen(f, sw);
   return(newpic);
}

/*    delete buffer     */
int e_close_buffer(BUFFER *b)
{
 if (b != NULL)
 {
  e_buffer_history_drop(b);
  e_buffer_rows_free(b);
  FREE(b);
 }
 return(0);
}

/** e_row_save_key - Give the status row the Save key that @line names, so a click on it saves. */
static void e_row_save_key(ECNT *cn, const char *line, const char *name)
{
 WpeRowKey save = { name, wpe_binding_key_code(WPE_ACT_SAVE, wpe_binding_style(cn->edopt)), 0 };

 e_row_keys(line, &save, 1);
}

/**
 * e_close_say_save_first - Tell the user how to keep text that came from a
 * pipe, when he asked to save it as the window closes.
 * @f: the window that stays open.
 *
 * What the user sees on the status row: "This window is not a file: save it
 * with Ctrl-S first" (F2 in the Borland key style), the key of the style in
 * use, so the line is true whichever he has chosen.
 */
void e_close_say_save_first(FENSTER *f)
{
 const char *key = wpe_binding_key_name(WPE_ACT_SAVE, wpe_binding_style(f->ed->edopt));
 char text[WPE_NAME_SIZE];

 if (key == NULL)
  key = "Save";
 if (wpe_write_window_is_from_pipe(f))
  (void)WPE_FMT_SHOWN(text, "This window is not a file: save it with %s first", key);
 else
  (void)WPE_FMT_SHOWN(text, "This window has no name: save it with %s first, and name it", key);
 e_row_save_key(f->ed, text, key);
 e_status_say_until_key(f, text);
}

#define E_BLOCK_NAME_CELLS 30   /* the file's name in the line about two windows */

/**
 * e_save_blocked - Must this window be left out of a save for many?
 * @f: a window with unsaved text.
 * Return: E_BLOCK_NO_NAME for a window with no name (it would be written as
 * Noname over the last one), else E_BLOCK_NONE.
 *
 * A window whose file changed under it is not known here: the write owner
 * leaves it unwritten when asked to save for many (wpe_write_many_set) and
 * marks it (FENSTER.write_refused); the caller then says E_BLOCK_CHANGED.
 */
int e_save_blocked(const FENSTER *f)
{
 if (wpe_write_window_has_no_name(f))
  return(E_BLOCK_NO_NAME);
 return(E_BLOCK_NONE);
}

/**
 * e_save_blocked_say - Bring a window that was not written to the front and
 * say why.
 * @cn: the desktop; @f: the window; @why: E_BLOCK_NO_NAME or E_BLOCK_CHANGED.
 *
 * What the user sees: the window in front, and on the status row either that
 * it has no name and how to give it one, or which file changed since the
 * window read it (another window or program wrote it) and that F2 decides.
 */
void e_save_blocked_say(ECNT *cn, FENSTER *f, int why)
{
 char name[WPE_FIT_SIZE(E_BLOCK_NAME_CELLS)], text[WPE_NAME_SIZE];
 const char *key = wpe_binding_key_name(WPE_ACT_SAVE, wpe_binding_style(cn->edopt));

 e_window_raise(cn, f);
 if (why == E_BLOCK_NO_NAME)
 {
  e_close_say_save_first(f);
  return;
 }
 if (key == NULL)
  key = "Save";
 (void)wpe_fit_path(name, sizeof name, f->datnam, E_BLOCK_NAME_CELLS, 0);
 (void)WPE_FMT_SHOWN(text, "%s changed since this window read it and was not written: %s asks what to do",
                     name, key);
 e_row_save_key(cn, text, key);
 e_status_say_until_key(f, text);
}

/* What the quit left unwritten is said between two keys, after the quit's box
   is gone, because the quit's settle is a callback of the end owner and a
   callback does not paint.  The window travels as the entry's data and is
   looked up when the work runs: it may have been closed meanwhile, and
   e_window_is_open never reads a window that ended. */

/** Say that a window with no name was not written, at the key loop's turn. */
static void e_blocked_no_name_turn(void *data)
{
 if (WpeEditor != NULL && e_window_is_open(WpeEditor, (FENSTER *)data))
  e_save_blocked_say(WpeEditor, (FENSTER *)data, E_BLOCK_NO_NAME);
}

/** Say that a window's file changed since it read it, at the turn. */
static void e_blocked_changed_turn(void *data)
{
 if (WpeEditor != NULL && e_window_is_open(WpeEditor, (FENSTER *)data))
  e_save_blocked_say(WpeEditor, (FENSTER *)data, E_BLOCK_CHANGED);
}

/**
 * e_save_blocked_say_at_turn - Say it once the quit's box is gone.
 * @f: the window that was not written; @why: what e_save_blocked said.
 */
static void e_save_blocked_say_at_turn(FENSTER *f, int why)
{
 if (why == E_BLOCK_NO_NAME)
  (void)wpe_paint_at_turn(e_blocked_no_name_turn, f, "a window has no name");
 else
  (void)wpe_paint_at_turn(e_blocked_changed_turn, f, "a file changed under a window");
}

/**
 * e_close_save_failed - Save a window the user agreed to save before closing.
 * @f: the window being closed.
 *
 * When the write fails (a read-only folder, a full disk) the editor has
 * already shown the reason, and when the user answers No to the question
 * about NUL bytes the file was left as it was on purpose.  Either way the
 * text exists only in this window, so the caller must keep the window open
 * and the edits with it.
 *
 * A window whose text came from a pipe has no file to save into, and no
 * box is opened from here: the status row names the Save key, which opens
 * Save As, and the window and its text stay.
 *
 * Return: nonzero when the file was not written, 0 when it was.  A window
 * with nothing to write (a file manager) counts as written, so it closes.
 */
static int e_close_save_failed(FENSTER *f)
{
 if (wpe_write_window_has_no_name(f))
 {
  e_close_say_save_first(f);
  return(1);
 }
 return(e_save(f) != WPE_WRITE_WRITTEN);
}

/**
 * e_close_remove_one - Remove one of a closing window's copies.
 * @f: the window; @suffix: ".ASV" or ".ESV"; @own: the copy this window
 * made or read in this session.
 *
 * What the user gets: a window that made no copy asks nothing of its folder, so
 * an unchanged file of a mount that stopped answering still closes.
 */
static void e_close_remove_one(FENSTER *f, const char *suffix, const WpeFileIdentity *own)
{
 char *path;
 int n;

 if (!wpe_seen_known(own))
  return;
 /* The copy may have the first free name (NAME.ASV.2); removal is by identity,
    so only the very file this window wrote or read goes. */
 for (n = 1; n <= E_COPY_NAMES_MAX; n++)
 {
  path = e_copy_path_numbered(f, suffix, n);
  if (path == NULL)
   return;
  wpe_write_copy_remove(path, own);
  FREE(path);
 }
}

/**
 * e_close_remove_copies - Remove the autosave and recovery copies this
 * window made, when it closes.
 * @f: the window, still whole.
 *
 * What the user gets: closing a window leaves no .ASV of its own autosave
 * beside the file, found in the window's own folder, and a .ESV it was
 * recovered from is removed with it.  A .ASV or .ESV from an earlier
 * session, one the user made, a link or another user's file is never
 * removed: only the very file this window wrote or read.
 */
static void e_close_remove_copies(FENSTER *f)
{
 if (f->dirct == NULL || f->datnam == NULL)
  return;
 /* A window that autosaved has a copy to take away, but not from a folder that stopped answering:
    the copy stays there and the window closes. */
 if (!wpe_seen_known(&f->copies.asv) && !wpe_seen_known(&f->copies.esv))
  return;
 if (!wpe_far_answers(f->dirct, WPE_FAR_ANSWER_MS))
  return;
 e_close_remove_one(f, ".ASV", &f->copies.asv);
 e_close_remove_one(f, ".ESV", &f->copies.esv);
}

/**
 * e_window_has_unsaved_work - Has this window text that a quit would lose?
 * @f: a window of the desk.
 * Return: 1 for a text window whose changes are not on disk (or came from a
 * pipe and are on no disk), else 0.
 *
 * What the user gets: one answer to "is this window unsaved?" for the window
 * that asks at close and for the quit that asks once for all of them.  A file
 * manager, a project list and what the editor writes itself never count.
 */
int e_window_has_unsaved_work(const FENSTER *f)
{
 if (f->dtmd == DTMD_FILEMANAGER || f->dtmd == DTMD_DATA)
  return(0);
 return(f->save != 0 && f->ins != 8 && wpe_write_window_asks_at_close(f));
}

/**
 * e_unsaved_question_text - The question a single unsaved file is asked in.
 * @text/@n: the storage; @f: the window.
 */
static void e_unsaved_question_text(char *text, size_t n, const FENSTER *f)
{
 (void)wpe_fmt_shown(text, n, "File %s NOT saved!\nDo you want to save File ?",
                     f->datnam);
}

/**
 * e_end_holds_work - Does the assistant work from this window?
 * @f: the window.
 * Return: 1 when ending it would end a running task.
 */
static int e_end_holds_work(FENSTER *f)
{
#ifdef WPE_AI
 return(wpe_ai_window_holds_work(f));
#else
 (void)f;
 return(0);
#endif
}

/**
 * e_end_confirm_work - Ask before he closes a window the assistant works from.
 * @f: the window.
 *
 * Enter and Esc are Cancel: the window stays and the work goes on.  Work that
 * ended while the box was up needs no more than the same answer.
 * Return: 1 when the user kept the window, 0 to end it.
 */
static int e_end_confirm_work(FENSTER *f)
{
 static char question[] = "The assistant works from this window:\nclosing it ends the work.";

 return(e_message_box(&e_msg_end_work, "Close the window?", question, f, WPE_ESC, E_MESSAGE_ONE_OFF, NULL, NULL)
        != E_MSG_END_WORK);
}

/**
 * e_end_confirm - The questions asked before a window ends.
 * @f: the window about to end, still whole.
 *
 * What the user gets: closing a file with unsaved text asks "save?" once and
 * answering Esc keeps the window; a project list whose file cannot be
 * written stays open and says why.  Other windows end without a question.
 * Return: nonzero when the user kept the window.
 */
static int e_end_confirm(FENSTER *f)
{
 char text[256];
 int c;

 if (f->dtmd == DTMD_FILEMANAGER)
  return(0);
 if (f->dtmd == DTMD_DATA)
 {
#ifdef PROG
  /* A project list the file refuses stays in its window; the box said why. */
  if (e_window_list_kind(f) == WPE_LISTKIND_PROJECT_FILES &&
      e_prj_save_before_close(f) != 0)
   return(1);
#endif
  return(0);
 }
 if (e_window_has_unsaved_work(f))
 {
  e_unsaved_question_text(text, sizeof(text), f);
  c = e_message(1, text, f);
  if (c == WPE_ESC)
   return(1);
  if (c == 'Y' && e_close_save_failed(f))
   return(1);
 }
 return(0);
}

/**
 * e_end_release_filemanager - Free what a File Manager held.
 * @f: the File Manager's window.
 * Return: 1, the window under it paints its frame again.
 */
static int e_end_release_filemanager(FENSTER *f)
{
 FLBFFR *b = e_window_release_files(f);

 e_fl_say_forget(b->fw);              /* the marked row's name goes with the window */
 FREE(f->dirct);
 FREE(b->rdfile);
 freedf(b->df);  freedf(b->fw->df);
 freedf(b->dd);  freedf(b->cd);  freedf(b->dw->df);
 FREE(b->fw);
 FREE(b->dw);
 FREE(b);
 return(1);
}

/**
 * e_end_release_list - Free the rows a list window held.
 * @f: the list window.
 * Return: 1 when the window under it paints its frame again: after a list
 * of results or the project's files, which cover its frame.
 */
static int e_end_release_list(FENSTER *f)
{
 FLWND *fw = e_window_list(f);
 WpeListKind swt = e_window_list_kind(f);   /* before the release: the window is gone after */

 (void)e_window_release_list(f);   /* the close is certain now */
 if (f->dirct)
  FREE(f->dirct);
 if (wpe_listsel_is_result_kind(swt))
  freedf(fw->df);                /* made for this window; a project's list is the project's */
 if (swt == WPE_LISTKIND_PROJECT_FILES)
  FREE(f->datnam);               /* the title e_prj_ob_btt made; every other list's is a constant */
 FREE(fw);
 return(wpe_listsel_is_result_kind(swt) || swt == WPE_LISTKIND_PROJECT_FILES);
}

/**
 * e_end_release_text - Free the text, names and copies of a text window.
 * @f: the window.
 * Return: 1, the window under it paints its frame again.
 */
static int e_end_release_text(FENSTER *f)
{
#ifdef DEBUGGER
 e_d_brk_window_closing(f);        /* while its text is still there */
#endif
 e_close_remove_copies(f);
 /* The build's and the debugger's own panes keep their buffer for the next
    window that opens them; a file's text goes with the window.  Which of
    the two this window is, is the pane the editor opened and never the
    title it carries, so a file the user named "Messages" is closed like
    any other file and the pane's buffer is not freed under it. */
 if (e_window_pane(f) == WPE_PANE_MESSAGES ||
     e_window_pane(f) == WPE_PANE_WATCHES)
  e_window_text(f)->f = NULL;   /* kept for the next window: no window to keep in step */
 else
  e_close_buffer(e_window_text(f));
 if (f->dtmd == DTMD_HELP && f->ins == 8)
  e_help_free(f);
 if (f->datnam != NULL)
  FREE(f->datnam);
 if (f->dirct != NULL)
  FREE(f->dirct);
 /* c_sw -- the per-line syntax-continuation state array (e_sc_txt), grown by
    the buffer's owner as the file is read.  It is freed and rebuilt on
    re-highlight (we_progn.c, we_fl_unix.c) but was never freed at window
    close, so each editor window leaked it. */
 if (f->c_sw != NULL)
 {
  FREE(f->c_sw);
  f->c_sw = NULL;
 }
 if (e_window_screen(f) != NULL)
 {
  /* s->brp -- the per-screen breakpoint-line array, MALLOCed in e_edit and
     grown by e_brk_schirm/e_breakpoint -- is owned by the SCHIRM and must be
     freed with it, else every window close (editor and Messages alike) leaks
     it (valgrind: definitely lost at e_brk_schirm we_debug.c:1748). */
  if (e_window_screen(f)->brp != NULL)
   FREE(e_window_screen(f)->brp);
  FREE(e_window_screen(f));
 }
 return(1);
}

/**
 * e_end_release - Free what an ending window held, whatever its kind.
 * @f: the window, still whole.
 * Return: nonzero when the window now on top paints its frame again.
 */
static int e_end_release(FENSTER *f)
{
 int repaint;

 if (f->dtmd == DTMD_FILEMANAGER)
  repaint = e_end_release_filemanager(f);
 else if (f->dtmd == DTMD_DATA)
  repaint = e_end_release_list(f);
 else
  repaint = e_end_release_text(f);
 e_free_find(&f->fd);
 return(repaint);
}

/* The file name of the window that is ending, kept from before its name is
   freed (e_end_release) to when what it covered is given back (e_end_unshow);
   "" for a window that holds no file. */
static char e_end_file_name[WPE_PATH_SIZE];

/**
 * e_end_keep_file_name - Keep the name of the file an ending window holds.
 * @f: the window, still whole.
 *
 * What the user gets: once the window is off the desk, a window that shared
 * that file name gets its plain title back at once (e_end_unshow).  A name
 * too long to keep is not kept, and then nothing is redrawn beyond the top.
 */
static void e_end_keep_file_name(const FENSTER *f)
{
 const char *name = e_window_file_name(f);

 e_end_file_name[0] = '\0';
 if (name == NULL)
  return;
 if (WPE_FMT_WHOLE(e_end_file_name, "%s", name) != WPE_FMT_OK)
  e_end_file_name[0] = '\0';
}

/**
 * e_end_notices - Tell whoever keeps a pointer to a window that it ends.
 * @f: the window, still whole.
 *
 * What the user gets: a background assistant task started from the window,
 * and the language server's news, let go of it before its name, buffer and
 * screen are freed, so the next heartbeat paints through nothing that is
 * gone.  Told for every kind of window.
 */
static void e_end_notices(FENSTER *f)
{
 e_end_keep_file_name(f);
#ifdef WPE_AI
 wpe_ai_window_closing(f);
#endif
#ifdef DEBUGGER
 e_lsp_window_closing(f);
#endif
 e_msg_window_closing(f);
 wpe_pmsg_window_closing(f);
 wpe_paint_window_closing(f);
#ifdef DEBUGGER
 /* The Stack window's kept rows end with its listing. */
 e_d_stack_window_closing(f);
#endif
 (void)f;
}

/** Bring the window at stack position @num to the top, so its end is asked about on screen. */
static void e_end_raise(FENSTER *f, int num)
{
 e_switch_window(num, f);
}

/** Give back the picture a window covered. */
static void e_end_unshow(FENSTER *f)
{
 e_close_view(f->pic, 1);
 if (e_end_file_name[0])
  e_win_twin_titles_redraw(f, e_end_file_name);
 e_end_file_name[0] = '\0';
}

/** Paint the frame of the window that is on top after an end. */
static void e_end_repaint_top(FENSTER *top)
{
 e_ed_rahmen(top, 1);
 e_refresh();
}

/* The names of unsaved windows in the quit box's line: each is cut to this
   many cells, and the room kept for ", and N more" when names are left out. */
#define E_QUIT_NAME_CELLS  20
#define E_QUIT_MORE_CELLS  16
#define E_QUIT_NO_NAME     " (no name)"      /* after the title of a window with no name */
/* A line of the quit box is at most this many cells, and at least this many
   whatever the screen: the box wraps at four fifths of the screen's width. */
#define E_QUIT_LINE_CELLS_MAX  120
#define E_QUIT_LINE_CELLS_MIN  20
#define E_QUIT_LINE_MARGIN     2

/**
 * e_quit_line_cells - The widest a line of the quit box may be on this screen.
 * Return: four fifths of the screen's columns less a margin, so no line
 * wraps and the buttons keep their row.
 */
static int e_quit_line_cells(void)
{
 int cells = (int)(0.8 * MAXSCOL) - E_QUIT_LINE_MARGIN;

 if (cells > E_QUIT_LINE_CELLS_MAX)
  cells = E_QUIT_LINE_CELLS_MAX;
 if (cells < E_QUIT_LINE_CELLS_MIN)
  cells = E_QUIT_LINE_CELLS_MIN;
 return(cells);
}

/* The room a check box's words keep free for its mark, the box's margins and its frame, so the whole box
   (the words, E_MSG_CHECK_COLS and the frame) is not wider than the screen: a box that does not fit is held
   and takes no letter of its check box. */
#define E_QUIT_CHECK_ROOM 21
#define E_QUIT_CHECK_CELLS_MIN 10

/**
 * e_quit_check_cells - The widest the words of the quit box's check box may be.
 * Return: what the screen holds beside its mark and the frame.
 */
static int e_quit_check_cells(void)
{
 int cells = MAXSCOL - E_QUIT_CHECK_ROOM;

 if (cells < E_QUIT_CHECK_CELLS_MIN)
  cells = E_QUIT_CHECK_CELLS_MIN;
 if (cells > E_QUIT_LINE_CELLS_MAX)
  cells = E_QUIT_LINE_CELLS_MAX;
 return(cells);
}

/**
 * e_unsaved_count - How many windows have text a quit would lose.
 * Return: their number.  Only reads: the loop may call it at any time.
 */
static int e_unsaved_count(void)
{
 ECNT *cn = WpeEditor;
 int i, n = 0;

 if (cn == NULL)
  return(0);
 for (i = 1; i <= cn->mxedt; i++)
  if (e_window_has_unsaved_work(cn->f[i]))
   n++;
 return(n);
}

/* The start and the step of the hash the mark of the unsaved windows is. */
#define E_MARK_START 5381UL
#define E_MARK_STEP  33UL

/** Fold the bytes of @text into the hash @h. */
static unsigned long e_mark_text(unsigned long h, const char *text)
{
 if (text == NULL)
  return(h);
 while (*text)
  h = h * E_MARK_STEP + (unsigned char)*text++;
 return(h);
}

/**
 * e_unsaved_mark - A number that names the unsaved windows themselves.
 * Return: a hash of each unsaved window's folder, name and identity, so the
 * quit asks again when another window is unsaved at the same count, and
 * never because a resize cut the line that names them differently.
 */
static unsigned long e_unsaved_mark(void)
{
 ECNT *cn = WpeEditor;
 unsigned long h = E_MARK_START;
 int i;

 for (i = 1; cn != NULL && i <= cn->mxedt; i++)
 {
  if (!e_window_has_unsaved_work(cn->f[i]))
   continue;
  h = e_mark_text(h, cn->f[i]->dirct);
  h = e_mark_text(h, cn->f[i]->datnam);
  h = h * E_MARK_STEP + (unsigned long)(uintptr_t)cn->f[i];
 }
 return(h);
}

/**
 * e_unsaved_say - The quit box's line about unsaved windows.
 * @out/@n: the storage; @count: how many windows are unsaved.
 *
 * "2 files have unsaved changes: a.c, b.c": the count first and whole, then
 * as many names as fit the line, each cut by the fit owner, then
 * ", and N more".  Where not one name fits there is no colon, and a line too
 * short for these words has shorter ones.
 */
#define E_QUIT_COUNT_CELLS 30        /* "99 files have unsaved changes" and one more digit */
static void e_unsaved_say(char *out, size_t n, int count)
{
 char name[WPE_FIT_SIZE(E_QUIT_NAME_CELLS)];
 ECNT *cn = WpeEditor;
 int i, shown = 0, room = e_quit_line_cells();
 WpeFmtText text;

 wpe_fmt_begin_shown(&text, out, n);
 if (count == 1)
  wpe_fmt_add(&text, "1 file has unsaved changes");
 else if (room < E_QUIT_COUNT_CELLS)
  wpe_fmt_add(&text, "%d files are not saved", count);
 else
  wpe_fmt_add(&text, "%d files have unsaved changes", count);
 for (i = 1; cn != NULL && i <= cn->mxedt; i++)
 {
  int need, reserve;

  if (!e_window_has_unsaved_work(cn->f[i]))
   continue;
  (void)wpe_fit_path(name, sizeof name, cn->f[i]->datnam, E_QUIT_NAME_CELLS, 0);
  need = wpe_fit_cells(out) + 2 + wpe_fit_cells(name);
  if (wpe_write_window_has_no_name(cn->f[i]))
   need += wpe_fit_cells(E_QUIT_NO_NAME);
  reserve = (count - shown > 1) ? E_QUIT_MORE_CELLS : 0;
  if (need + reserve > room)
   break;                    /* the count stays whole; names go while they do not fit */
  if (shown == 0)
   wpe_fmt_add(&text, ": %s", name);
  else
   wpe_fmt_add(&text, ", %s", name);
  if (wpe_write_window_has_no_name(cn->f[i]))
   wpe_fmt_add(&text, E_QUIT_NO_NAME);
  shown++;
 }
 if (shown > 0 && shown < count)
  wpe_fmt_add(&text, ", and %d more", count - shown);
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED)
  out[0] = '\0';
}

/**
 * e_unsaved_settle - Write the unsaved windows, or leave them.
 * @save: 1 to write them, 0 to leave them for the close.
 * Return: 0, or 1 when the quit must not go on: a file was refused (its own
 * box said why) or a window has no file to write into (the status row says
 * so).
 *
 * Each window is written with e_save, never e_saveall.  A window that
 * failed does not stop the others: they are written and no longer pending.
 * A window with no name (a pipe's, or File > New's) is never written under
 * its placeholder title, and a window whose file changed since it read it
 * (another window or program wrote it) is not written over it and not asked
 * about, file by file, here.  The quit stays off, the first such window is
 * brought to the front, and the status row says what it needs.  Save As is a
 * window of its own the main loop runs, so the user names it and quits again.
 */
static int e_unsaved_settle(int save)
{
 ECNT *cn = WpeEditor;
 FENSTER *blocked = NULL;
 int i, why, blocked_why = E_BLOCK_NONE, failed = 0;

 if (!save || cn == NULL)
  return(0);
 wpe_write_many_set(1);             /* a file changed under a window is not asked about */
 for (i = 1; i <= cn->mxedt; i++)
 {
  FENSTER *f = cn->f[i];

  if (!e_window_has_unsaved_work(f))
   continue;
  why = e_save_blocked(f);
  if (why == E_BLOCK_NONE && e_save(f) != WPE_WRITE_WRITTEN)
  {
   failed = 1;
   if (f->write_refused)
    why = E_BLOCK_CHANGED;
  }
  if (why != E_BLOCK_NONE && blocked == NULL)
  {
   blocked = f;
   blocked_why = why;
  }
  if (why != E_BLOCK_NONE)
   failed = 1;
 }
 wpe_write_many_set(0);
 if (blocked != NULL)
  e_save_blocked_say_at_turn(blocked, blocked_why);
 return(failed);
}

/**
 * e_endwork_unsaved_window - The unsaved window a single-file quit asks about.
 * Return: the first one, or NULL.
 */
static FENSTER *e_endwork_unsaved_window(void)
{
 ECNT *cn = WpeEditor;
 int i;

 for (i = 1; cn != NULL && i <= cn->mxedt; i++)
  if (e_window_has_unsaved_work(cn->f[i]))
   return(cn->f[i]);
 return(NULL);
}

/**
 * e_endwork_box_one_file - The box a single unsaved file has always had.
 * @over: the window it is shown over.
 * Return: Yes saves, No leaves the file, Esc and Cancel stay.
 */
static WpeEndworkAnswer e_endwork_box_one_file(FENSTER *over)
{
 FENSTER *f = e_endwork_unsaved_window();
 char text[256];
 int c;

 if (f == NULL)
  return(WPE_ENDWORK_ANSWER_STAY);
 e_unsaved_question_text(text, sizeof text, f);
 c = e_message(1, text, over);
 if (c == 'Y')
  return(WPE_ENDWORK_ANSWER_SAVE);
 if (c == 'N')
  return(WPE_ENDWORK_ANSWER_DROP);
 return(WPE_ENDWORK_ANSWER_STAY);
}

/**
 * e_endwork_key_of - The key that presses a quit box's default button.
 * @q: the question.
 * Return: Esc for Cancel, else the key of the button that saves or quits.
 */
static int e_endwork_key_of(const WpeEndworkQuestion *q)
{
 if (q->default_answer == WPE_ENDWORK_ANSWER_STAY)
  return(WPE_ESC);
 if (q->default_answer == WPE_ENDWORK_ANSWER_SAVE)
  return(AltS);
 return(AltQ);
}

/**
 * e_endwork_make_words - The quit box's lines and its check box's label, cut for the screen as it is.
 * @ud: the question; @text/@text_size: the lines, one a kind, joined; @label/@label_size: the check box's words.
 *
 * Run at the opening and at every new screen size, so the names of the unsaved files and the wastebasket's
 * words follow the width the box has now.
 */
static void e_endwork_make_words(void *ud, char *text, size_t text_size, char *label, size_t label_size)
{
 const WpeEndworkQuestion *q = ud;
 char line[WPE_FIT_SIZE(E_QUIT_LINE_CELLS_MAX)], said[WPE_FIT_SIZE(E_QUIT_LINE_CELLS_MAX)];
 WpeFmtText joined;
 int i, lines = 0;

 wpe_fmt_begin_shown(&joined, text, text_size);
 for (i = 0; i < q->count; i++)
 {
  /* The sentence is made again for the screen as it is: the owner's copy was cut for the size it opened at. */
  if (wpe_endwork_say_line(q->ids[i], q->counts[i], said, sizeof said) != 0)
   WPE_FMT_SHOWN(said, "%s", q->lines[i]);
  (void)wpe_fit_start(line, sizeof line, said, e_quit_line_cells());
  if (i == q->choice_at)
  {
   (void)wpe_fit_start(label, label_size, line, e_quit_check_cells());
   continue;
  }
  wpe_fmt_add(&joined, "%s%s", lines ? "\n" : "", line);
  lines++;
 }
 if (wpe_fmt_end(&joined, NULL) == WPE_FMT_FAILED)
  text[0] = '\0';
}

/**
 * e_endwork_box_list - The box that says what is pending, one line a kind.
 * @q: the question; @over: the window it is shown over.
 * Return: the button pressed: "Save all and quit", "Quit without saving",
 * or Cancel (and Esc).
 */
static WpeEndworkAnswer e_endwork_box_list(WpeEndworkQuestion *q, FENSTER *over)
{
 static char text[WPE_ENDWORK_KINDS_MAX * (WPE_FIT_SIZE(E_QUIT_LINE_CELLS_MAX) + 1)];
 static char check_label[WPE_FIT_SIZE(E_QUIT_LINE_CELLS_MAX)];
 const E_MsgTable *table = q->save_shown ? &e_msg_quit : &e_msg_quit_only;
 E_MsgCheck check = { check_label, AltE, q->choice };
 E_MsgCheck *check_arg = q->choice_at >= 0 ? &check : NULL;
 E_MsgWords words = { e_endwork_make_words, q, text, sizeof text, check_label, sizeof check_label };
 int answer;

 e_endwork_make_words(q, text, sizeof text, check_label, sizeof check_label);
 answer = e_message_box(table, q->title, text, over, e_endwork_key_of(q),
                        E_MESSAGE_ONE_OFF, check_arg, &words);
 if (check_arg != NULL)
  q->choice = check.on;
 if (answer == E_MSG_SAVE_ALL)
  return(WPE_ENDWORK_ANSWER_SAVE);
 if (answer == E_MSG_DROP)
  return(WPE_ENDWORK_ANSWER_DROP);
 return(WPE_ENDWORK_ANSWER_STAY);
}

/**
 * e_endwork_box - Show the one question of a quit.
 * @q: what is pending, as the owner built it.
 * Return: what the user chose; Esc is Cancel.
 */
static WpeEndworkAnswer e_endwork_box(WpeEndworkQuestion *q)
{
 ECNT *cn = WpeEditor;
 FENSTER *over;

 if (cn == NULL)
  return(WPE_ENDWORK_ANSWER_STAY);
 over = cn->f[cn->mxedt];
 if (q->form == WPE_ENDWORK_ONE_FILE)
  return(e_endwork_box_one_file(over));
 return(e_endwork_box_list(q, over));
}

/** Say a start-up failure of the end-work registry on the terminal. */
static void e_endwork_voice(const char *line)
{
 fputs("xwpe: ", stderr);
 wpe_print_shown_units(stderr, line);
 fputc('\n', stderr);
}

/** Put a line of the end-work owner in the editor's trace. */
static void e_endwork_trace(const char *line)
{
 wpe_ui_trace("%s", line);
}

/**
 * e_endwork_register_windows - Name the work the windows hold: unsaved text.
 *
 * Called with the window owner's other start-up, before the first window.
 * Also tells the end-work owner where to show its question, say its
 * failures and trace.
 */
static void e_endwork_register_windows(void)
{
 static const WpeEndworkKind unsaved = {
  .id = WPE_ENDWORK_UNSAVED_ID,
  .fate = WPE_ENDWORK_SAVED,
  .count = e_unsaved_count,
  .say = e_unsaved_say,
  .settle = e_unsaved_settle,
  .mark = e_unsaved_mark
 };

 wpe_endwork_voice_set(e_endwork_voice);
 wpe_endwork_trace_set(e_endwork_trace);
 wpe_endwork_box_set(e_endwork_box);
 (void)wpe_endwork_register(&unsaved);
#ifdef UNIX
 WpeWastebasketEndworkRegister();
#endif
}

/**
 * e_window_end_install - Give the owner of a window's end what it needs.
 *
 * Called once at start.  What the user gets: every way of closing a window
 * goes through one function that asks the save question, lets go of the
 * window's holders and repaints the desk in one order.
 */
void e_window_end_install(void)
{
 WpeWindowEnd end;

 end.raise = e_end_raise;
 end.confirm = e_end_confirm;
 end.holds_work = e_end_holds_work;
 end.confirm_work = e_end_confirm_work;
 end.release = e_end_release;
 end.unshow = e_end_unshow;
 end.repaint_top = e_end_repaint_top;
 e_window_end_hooks_set(&end);
 e_window_notice_hook_set(e_end_notices);
 e_endwork_register_windows();
}

/*    Toggle among windows  */
int e_rep_win_tree(ECNT *cn)
{
 int i;

 if (cn->mxedt <= 0) return(0);
 ini_repaint(cn);
 for ( i = 1; i < cn->mxedt; i++)
 {
  e_firstl(cn->f[i], 0);
  e_schirm(cn->f[i], 0);
 }
 e_firstl(cn->f[i], 1);
 e_schirm(cn->f[i], 1);
 e_cursor(cn->f[i], 1);
 end_repaint();
 return(0);
}

static void e_ed_free_stack_views(ECNT *cn);

/**
 * e_window_overlapped - Does a window nearer the front cover part of the
 * window in slot @at?
 * @cn: the desk; @at: the slot (1 to mxedt); @panes: 1 to count a pane of the
 * bottom strip over another one too.
 *
 * The panes of the bottom strip (Messages, Watches, the assistant) take
 * turns in it: the one written last is shown, as the strip always did, so
 * for a writer one never counts as covering another.  A file window over the
 * strip, a zoomed one, does.
 * Return: 1 when one of the windows above it shares a cell with it.
 */
static int e_window_overlapped(const ECNT *cn, int at, int panes)
{
 const FENSTER *f = cn->f[at];
 int docked = !panes && e_win_is_bottom_docked(f);
 int i;

 for (i = at + 1; i <= cn->mxedt; i++)
 {
  const FENSTER *o = cn->f[i];

  if (docked && e_win_is_bottom_docked(o))
   continue;
  if (o->a.x <= f->e.x && o->e.x >= f->a.x &&
      o->a.y <= f->e.y && o->e.y >= f->a.y)
   return(1);
 }
 return(0);
}

/**
 * e_window_covered - Is part of a window hidden by a window nearer the front?
 * @f: the window; one that is not on the desk is not covered.
 *
 * For a writer that also puts the caret or a frame on the window it wrote:
 * a window the user cannot see whole gets neither.
 * Return: 1 when a window above it shares a cell with it.
 */
int e_window_covered(FENSTER *f)
{
 int at = e_window_slot(WpeEditor, f);

 if (at < 1)
  return(0);
 return(e_window_overlapped(WpeEditor, at, 0));
}

/**
 * e_window_behind - Is a window behind another one, a pane of its own strip too?
 * @f: the window; one that is not on the desk is not.
 *
 * For a line written in Messages that the user has to know of: with the
 * Watches or a file over Messages the line is out of sight.
 * Return: 1 when a window above it shares a cell with it.
 */
int e_window_behind(FENSTER *f)
{
 int at = e_window_slot(WpeEditor, f);

 return(at >= 1 && e_window_overlapped(WpeEditor, at, 1));
}

/**
 * e_window_hidden - Is nothing of a window on the screen, one nearer the
 * front lying over all of it?
 * @f: the window; one that is not on the desk is not hidden.
 *
 * For a writer whose lines the user would never see (a pane under a zoomed
 * file): it says on the status row where they are, and puts no question
 * there.
 * Return: 1 when a window above it holds its whole rectangle.
 */
int e_window_hidden(FENSTER *f)
{
 int i, at = e_window_slot(WpeEditor, f);

 if (at < 1)
  return(0);
 for (i = at + 1; i <= WpeEditor->mxedt; i++)
 {
  const FENSTER *o = WpeEditor->f[i];

  if (e_win_is_bottom_docked(o))
   continue;
  if (o->a.x <= f->a.x && o->e.x >= f->e.x &&
      o->a.y <= f->a.y && o->e.y >= f->e.y)
   return(1);
 }
 return(0);
}

/**
 * e_window_show_written - Show the new text of a window the editor wrote to
 * by itself: a report window's new line (a language server's Doctor), the
 * problem marks the server published for a file.
 * @f: the window written to; one that was closed meanwhile is not drawn.
 *
 * What the user gets: the new text appears at once wherever the window can
 * be seen, and a window behind the one the user works in is never drawn over
 * it, so the Doctor report the server pushes into its window behind a file
 * does not show inside that file's frame as if the file had been replaced.
 * A window nothing covers is drawn alone; one partly covered is drawn with
 * the desk, in the order of the stack, and the windows in front take a new
 * picture of what is under them, so moving, unzooming or closing one shows
 * the new text and not the old.  Either way the caret stays in the
 * window in front, where the user's next key goes.  The trace names each
 * paint and the window it was for.
 */
void e_window_show_written(FENSTER *f)
{
 ECNT *cn = WpeEditor;
 int at = e_window_slot(cn, f);
 int pair_moved;

 if (at < 1)
  return;
 pair_moved =e_strip_pair_moved_take();
 if (pair_moved || e_window_overlapped(cn, at, 0))
 {
  wpe_ui_trace("paint written \"%s\" slot=%d of %d: %s, the desk",
               e_window_title_text(f), at, cn->mxedt,
               pair_moved ? "the strip pair moved" : "covered");
  e_ed_free_stack_views(cn);         /* the pictures under the windows in
                                        front still hold the old text */
  e_rep_win_tree(cn);
  e_refresh();
  return;
 }
 wpe_ui_trace("paint written \"%s\" slot=%d of %d: alone",
              e_window_title_text(f), at, cn->mxedt);
 e_schirm(f, 0);
 e_cursor(cn->f[cn->mxedt], 0);
 e_refresh();
}

/**
 * e_ed_free_stack_views - Drop the saved picture of every window before the
 * stack is reordered.
 * @cn: the editor's windows.
 *
 * Shared by the two moves that change which window is in front, so the
 * pictures of the windows are redrawn in their new order.
 */
static void e_ed_free_stack_views(ECNT *cn)
{
 int i;

 for (i = cn->mxedt; i >= 1; i--)
  e_free_view(&cn->f[i]->pic);
}

/**
 * e_ed_stack_settled - Make the window now in front the current one and
 * redraw the windows in their new order.
 * @cn: the editor's windows; @front: the number of the window now in front.
 *
 * The last step of the two moves that reorder the stack; each of them has
 * told e_window_stack_changed about its own writes before it calls this.
 */
static void e_ed_stack_settled(ECNT *cn, int front)
{
 cn->curedt = front;
 e_rep_win_tree(cn);
}

void e_switch_window(int num, FENSTER *f)
{
 ECNT *cn = f->ed;
 FENSTER *ft;
 int n, i, te;

 for (n = 1; cn->edt[n] != num && n < cn->mxedt; n++)
  ;
 if (n >= cn->mxedt) return;
 e_ed_free_stack_views(cn);
 ft = cn->f[n];
 te = cn->edt[n];
 for ( i = n; i < cn->mxedt; i++)
 {
  cn->edt[i] = cn->edt[i+1];
  cn->f[i] = cn->f[i+1];
 }
 cn->f[i] = ft;
 cn->edt[i] = te;
 /* A raise changes what is on top without changing how many windows there
    are, so it is counted too: a key loop that compared pointers would miss
    it, and go on with the payload it fetched for the window that was there
    before. */
 e_window_stack_changed();
 e_ed_stack_settled(cn, num);
}

/**
 * e_ed_front_to_back - Put the front window at the back of the stack.
 * @cn: the editor's windows.
 *
 * The one move that undoes e_ed_next: the stack turns the other way, so the
 * window that was second from the front comes to the front.  A sibling of
 * e_switch_window: both free the views, move one window, count the change and
 * make the new front current.
 */
static void e_ed_front_to_back(ECNT *cn)
{
 FENSTER *ft = cn->f[cn->mxedt];
 int te = cn->edt[cn->mxedt];
 int i;

 e_ed_free_stack_views(cn);
 for (i = cn->mxedt; i > 1; i--)
 {
  cn->edt[i] = cn->edt[i - 1];
  cn->f[i] = cn->f[i - 1];
 }
 cn->f[1] = ft;
 cn->edt[1] = te;
 e_window_stack_changed();
 e_ed_stack_settled(cn, cn->edt[cn->mxedt]);
}

/*    zoom windows   */
int e_ed_zoom(FENSTER *f)
{
 if (f->ed->mxedt > 0)
 {
  if(f->zoom == 0)
  {
   f->sa = e_set_pnt(f->a.x, f->a.y);
   f->se = e_set_pnt(f->e.x, f->e.y);
   f->a = e_set_pnt(0, 1);
   f->e = e_set_pnt(MAXSCOL-1, MAXSLNS-2);
   f->zoom = 1;
  }
  else
  {
   f->a = e_set_pnt(f->sa.x, f->sa.y);
   f->e = e_set_pnt(f->se.x, f->se.y);
   f->zoom = 0;
  }
  f->pic = e_ed_kst(f, f->pic, 1);
  if(f->pic == NULL)  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  e_cursor(f, 1);
  e_schirm(f, 1);
 }
 return(WPE_ESC);
}

/* The lowest row a docked pane may start at for Tile and Cascade to still
   arrange the file windows above it: a title row and three text rows. */
#define ARRANGE_MIN_STRIP_TOP 5
/* The last row Cascade may use when nothing is docked: above the status line. */
#define CASCADE_DEFAULT_BOTTOM_ROW (MAXSLNS - 2)
/* The last row Tile may use when nothing is docked: the lower third stays
   free for the Messages window a build will open. */
#define TILE_DEFAULT_BOTTOM_ROW (MAXSLNS - 2 - (MAXSLNS / 3 - 1))
/* Tile's "maxlines" is the screen height whose last window row is the tiles'
   bottom row; the tiles end two rows above it. */
#define TILE_LINES_BELOW_BOTTOM 2

/**
 * e_arrange_leaves_docked - Must Tile and Cascade leave this window where it is?
 * @cn: the desktop.
 * @f: the window.
 *
 * In the programming mode with the modern layout, Messages, Watches and the AI
 * pane keep their place at the bottom while the file windows are arranged, so
 * the compiler's output and the conversation stay readable after the command.
 * The "old style" tile option restores the original arrangement of every
 * window.
 * Return: 1 to leave the window alone, 0 to arrange it.
 */
static int e_arrange_leaves_docked(ECNT *cn, const FENSTER *f)
{
 if (cn->edopt & ED_OLD_TILE_METHOD)
  return 0;
 if (!WpeIsProg())
  return 0;
 return e_win_is_bottom_docked(f);
}

/**
 * e_tile_leaves_window - Must Tile leave this window where it is?
 * @cn: the desktop.
 * @f: the window.
 *
 * Besides the docked panes, the modern layout leaves the non-text windows
 * (the file manager, the data windows) alone, as they are not editors.
 * Return: 1 to leave the window alone, 0 to tile it.
 */
static int e_tile_leaves_window(ECNT *cn, const FENSTER *f)
{
 if (cn->edopt & ED_OLD_TILE_METHOD)
  return 0;
 if (!DTMD_ISTEXT(f->dtmd))
  return 1;
 return e_arrange_leaves_docked(cn, f);
}

/**
 * e_docked_strip_top - The first row a docked pane occupies.
 * @cn: the desktop.
 *
 * Return: the highest top row among the docked panes Tile and Cascade leave
 * alone, or MAXSLNS - 1 (the status line) when none is open.
 */
static int e_docked_strip_top(ECNT *cn)
{
 int i, top = MAXSLNS - 1;

 for (i = 1; i <= cn->mxedt; i++)
 {
  if (!e_arrange_leaves_docked(cn, cn->f[i])) continue;
  if (cn->f[i]->a.y < top)
   top = cn->f[i]->a.y;
 }
 return top;
}

/**
 * e_arranged_bottom_row - The last row Tile or Cascade may fill.
 * @cn: the desktop.
 * @default_bottom: the row used when nothing is docked.
 *
 * With a pane docked, the arranged file windows end on the row above it, so
 * the command never pushes a window under the compiler's output or the chat.
 * A pane that leaves no usable room above it (a tiny terminal) does not
 * shrink the arrangement.
 */
static int e_arranged_bottom_row(ECNT *cn, int default_bottom)
{
 int strip_top = e_docked_strip_top(cn);

 if (strip_top >= MAXSLNS - 1)
  return default_bottom;
 if (strip_top < ARRANGE_MIN_STRIP_TOP)
  return default_bottom;
 return strip_top - 1;
}

/**
 * e_count_cascaded - How many windows Cascade arranges.
 * @cn: the desktop.
 */
static int e_count_cascaded(ECNT *cn)
{
 int i, n = 0;

 for (i = 1; i <= cn->mxedt; i++)
  if (!e_arrange_leaves_docked(cn, cn->f[i]))
   n++;
 return n;
}

/**
 * e_cascade_place - Put one window on its step of the staircase.
 * @f: the window.
 * @step: its step, 1 for the window at the back of the stack.
 * @steps: the number of cascaded windows.
 * @bottom: the last row the staircase may use.
 *
 * Each step is one row down and one column right of the previous, so every
 * title stays visible and the active window (the last step) is on top.
 */
static void e_cascade_place(FENSTER *f, int step, int steps, int bottom)
{
 f->a = e_set_pnt(step - 1, step);
 f->e = e_set_pnt(MAXSCOL - 1 - steps + step, bottom - steps + step);
 e_window_placed_by_user(f);
}

/**
 * e_ed_cascade - Window > Cascade: stack the file windows as a staircase.
 * @f: the window the command came from.
 *
 * A docked pane (Messages, Watches, the AI pane) keeps its place and the
 * staircase ends above it, so a build's output or a conversation stays where
 * the user left it.
 */
int e_ed_cascade(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i, step = 0;
 int steps = e_count_cascaded(cn);
 int bottom = e_arranged_bottom_row(cn, CASCADE_DEFAULT_BOTTOM_ROW);

 if (cn->mxedt < 1)
  return 0; /* no windows open */
 for (i = 1; i <= cn->mxedt; i++)
 {
  e_free_view(&cn->f[i]->pic);
  if (e_arrange_leaves_docked(cn, cn->f[i]))
   continue;
  step++;
  e_cascade_place(cn->f[i], step, steps, bottom);
 }
 ini_repaint(cn);
 for ( i = 1; i < cn->mxedt; i++)
 {
  e_firstl(cn->f[i], 0);
  e_schirm(cn->f[i], 0);
 }
 e_firstl(cn->f[i], 1);
 e_schirm(cn->f[i], 1);
 e_cursor(cn->f[i], 1);
 end_repaint();
 return(0);
}

/*   Tile windows   */
int e_ed_tile(FENSTER *f)
{
 ECNT *cn = f->ed;
 POINT atmp[MAXEDT+1];
 POINT etmp[MAXEDT+1];
 int i, j, ni, nj;
 int editwin = 0; /* number of editor windows */
 int editorwin[MAXEDT + 1];
 int maxlines = MAXSLNS;

 for (i = cn->mxedt; i >= 1; i--)
 {
  if (e_tile_leaves_window(cn, cn->f[i]))
  {
   editorwin[i] = 0;
  }
  else
  {
   editwin++;
   editorwin[i] = 1;
  }
 }
 if (editwin < 1)
  return(0);
 if ((!(cn->edopt & ED_OLD_TILE_METHOD)) && (WpeIsProg()))
 {
  /* The tiles end above the docked strip: on the row over an open pane, else
     over the lower third kept free for Messages as before. */
  maxlines = e_arranged_bottom_row(cn, TILE_DEFAULT_BOTTOM_ROW)
             + TILE_LINES_BELOW_BOTTOM;
 }
 for (i = cn->mxedt; i >= 1; i--)
 {
  e_free_view(&cn->f[i]->pic);
 }
 for (ni = editwin, nj = 1; ni > 1; ni--)
 {
  nj = editwin / ni;
  if (editwin % ni)
   nj++;
  if (nj >= ni)
   break;
 }
 if (nj*ni < editwin)
  nj++;
 for (j = 0; j < nj; j++)
 {
  for (i = 0; i < ni; i++)
  {
   if (j == 0)
   {
    if (i == 0)
    {
     atmp[j*ni+i].x = i * MAXSCOL / ni;
     etmp[j*ni+i].x = (i + 1) * MAXSCOL / ni - 1;
     if (etmp[j*ni+i].x - atmp[j*ni+i].x < 26)
      etmp[j*ni+i].x = atmp[j*ni+i].x + 26;
    }
    else
    {
     etmp[j*ni+i].x = (i + 1) * MAXSCOL / ni - 1;
     atmp[j*ni+i].x = etmp[j*ni+i-1].x + 1;
     if (etmp[j*ni+i].x - atmp[j*ni+i].x < 26)
      etmp[j*ni+i].x = atmp[j*ni+i].x + 26;
     if (etmp[j*ni+i].x >= MAXSCOL)
     {
      etmp[j*ni+i].x = MAXSCOL - 1;
      atmp[j*ni+i].x = etmp[j*ni+i].x - 26;
     }
    }
   }
   else
   {
    atmp[j*ni+i].x = atmp[(j-1)*ni+i].x;
    etmp[j*ni+i].x = etmp[(j-1)*ni+i].x;
    /* make the last window full width */
    if ((j * ni + i) == (editwin - 1))
     etmp[j * ni + i].x = MAXSCOL - 1;
   }
  }
 }
 for (i = 0; i < ni; i++)
 {
  for (j = 0; j < nj; j++)
  {
   if (i == 0)
   {
    if (j == 0)
    {
     atmp[j*ni+i].y = j * (maxlines-2) / nj + 1;
     etmp[j*ni+i].y = (j + 1) * (maxlines-2) / nj;
     if (etmp[j*ni+i].y - atmp[j*ni+i].y < 3)
      etmp[j*ni+i].y = atmp[j*ni+i].y + 3;
    }
    else
    {
     etmp[j*ni+i].y = (j + 1) * (maxlines-2) / nj;
     atmp[j*ni+i].y = etmp[(j-1)*ni+i].y + 1;
     if (etmp[j*ni+i].y - atmp[j*ni+i].y < 3)
      etmp[j*ni+i].y = atmp[j*ni+i].y + 3;
     if (etmp[j*ni+i].y > maxlines - 2)
     {
      etmp[j*ni+i].y = maxlines - 2;
      atmp[j*ni+i].y = etmp[j*ni+i].y - 3;
     }
    }
   }
   else
   {
    atmp[j*ni+i].y = atmp[j*ni+i-1].y;
    etmp[j*ni+i].y = etmp[j*ni+i-1].y;
   }
  }
 }
 for (i = 0, j = 1; i < editwin; i++, j++)
 {
  while (!editorwin[j]) j++;
  cn->f[j]->a = e_set_pnt(atmp[i].x, atmp[i].y);
  cn->f[j]->e = e_set_pnt(etmp[i].x, etmp[i].y);
  cn->f[j]->zoom = 0; /* Make sure zoom is off */
 }
 ini_repaint(cn);
 for ( i = 1; i < cn->mxedt; i++)
 {
  e_firstl(cn->f[i], 0);
  e_schirm(cn->f[i], 0);
 }
 e_firstl(cn->f[i], 1);
 e_schirm(cn->f[i], 1);
 e_cursor(cn->f[i], 1);
 end_repaint();
 return(0);
}

/**
 * e_ed_bring_to_front - Bring the window in slot @slot to the front.
 * @f: the window the command came from; @slot: the window's slot.
 *
 * The one place the window commands that pick a window by its place in the
 * stack (next, previous) switch to it.
 */
static void e_ed_bring_to_front(FENSTER *f, int slot)
{
 e_switch_window(slot, f);
}

/*   call next window   */
int e_ed_next(FENSTER *f)
{
 if (f->ed->mxedt > 0) e_ed_bring_to_front(f, f->ed->edt[1]);
 return(0);
}

/**
 * e_ed_prev - Previous window: the window before the front one, in the order
 * Next walks.
 * @f: the window the command came from.
 *
 * What the user gets: Ctrl-PgUp and Ctrl-PgDn walk the same ring of windows
 * in opposite directions, so one key undoes the other whatever the number of
 * windows open (VS Code's next and previous editor).  With one window open it
 * does nothing.
 * Return: 0.
 */
int e_ed_prev(FENSTER *f)
{
 if (f->ed->mxedt > 1) e_ed_front_to_back(f->ed);
 return(0);
}

/**
 * e_pr_help_cell - Paint one character of a help page row at display column
 * @j, in the colour @frb.
 * Keeps the help branch of e_pr_line reading as what it paints, not as the
 * window arithmetic every cell repeats.
 */
static void e_pr_help_cell(FENSTER *f, int y, int j, int ch, int frb)
{
 e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1,
   y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1, ch, frb);
}

/**
 * e_pr_help_within - Whether a help mark's text goes on at byte @i of row
 * @y, shown at display column @j.
 * @stop: the byte that ends it.
 * The text of a link, of a headline or of a file name ends at its end mark,
 * at the end of the row's text or at the window's right edge, whichever
 * comes first: a page never paints past the edge or reads past the row.
 */
static int e_pr_help_within(FENSTER *f, int y, int i, int j, int stop)
{
 return i < wpe_row_len(e_window_text(f), y) && wpe_row_byte(e_window_text(f), y, i) != stop &&
   j < COL_NUM_ON_SCREEN_RIGHT;
}

/**
 * e_pr_help_link - Paint a button, a manual page button, a headline or a
 * highlight of a help or Info page.
 * @ip: the byte of the mark; on return the byte the text ended at.
 * @jp: the display column of the mark; on return the column to go on from.
 *
 * The user sees the link in the colour of its kind, from the mark to its end
 * mark; under X11 a box is drawn around it too (not around a highlight).
 */
static void e_pr_help_link(FENSTER *f, int y, int *ip, int *jp)
{
 SCHIRM *s = e_window_screen(f);
 int i = *ip, j = *jp, frb;
 int mark = wpe_row_byte(e_window_text(f), y, i);
#ifdef NEWSTYLE
 int k = (mark != HBB) ? j : -1;
#endif

 if (mark == HHD)
  frb = s->fb->hh.fb;
 else if (mark == HBB)
  frb = s->fb->hm.fb;
 else
  frb = s->fb->hb.fb;
 for (i++; e_pr_help_within(f, y, i, j, HED); i++, j++)
  e_pr_help_cell(f, y, j, wpe_row_byte(e_window_text(f), y, i), frb);
 j--;
#ifdef NEWSTYLE
 if (WpeIsXwin() && k >= 0)
  e_make_xrect(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + k + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
    f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1, 0);
#endif
 *ip = i;
 *jp = j;
}

/**
 * e_pr_help_end_page - Paint the rest of the row below the last page of a
 * help file as blank headline colour, from display column @j.
 * Gives the user a clean end of the page instead of what is behind it.
 */
static void e_pr_help_end_page(FENSTER *f, int y, int j)
{
 for (; j < COL_NUM_ON_SCREEN_RIGHT; j++)
  e_pr_help_cell(f, y, j, ' ', e_window_screen(f)->fb->hh.fb);
}

/**
 * e_pr_help_file_link - Paint a link to a file of a help page: its text up
 * to the colon, then the name, then the blanks to the end of the entry.
 * @frb: the colour the page's plain text has on this row.
 * @ip: the byte of the mark; on return the byte the entry ended at.
 * @jp: the display column of the mark; on return the column to go on from.
 *
 * The user sees the link text as a button and the name in the page's colour;
 * the part of the entry that is not shown is painted blank.
 */
static void e_pr_help_file_link(FENSTER *f, int y, int frb, int *ip, int *jp)
{
 int i = *ip, j = *jp, k = j;

 for (i++; e_pr_help_within(f, y, i, j, ':'); i++, j++)
  e_pr_help_cell(f, y, j, wpe_row_byte(e_window_text(f), y, i), e_window_screen(f)->fb->hb.fb);
#ifdef NEWSTYLE
 if (WpeIsXwin())
  e_make_xrect(f->a.x-NUM_COLS_OFF_SCREEN_LEFT+k+1, y-NUM_LINES_OFF_SCREEN_TOP+f->a.y+1,
    f->a.x-NUM_COLS_OFF_SCREEN_LEFT+j, y-NUM_LINES_OFF_SCREEN_TOP+f->a.y+1, 0);
#endif
 for (; e_pr_help_within(f, y, i, j, HED); i++, j++)
  e_pr_help_cell(f, y, j, wpe_row_byte(e_window_text(f), y, i), frb);
 for (i++; e_pr_help_within(f, y, i, j, HED); i++, j++)
  e_pr_help_cell(f, y, j, ' ', frb);
 for (; e_pr_help_within(f, y, i, j, '.'); i++, j++)
  e_pr_help_cell(f, y, j, ' ', frb);
 j--;
 *ip = i;
 *jp = j;
}

/**
 * e_pr_row_unit - Paint one unit of a text row at display column @j of
 * window @f's row @y, in the colour @frb.
 * @u: the unit the walk of the row gave; @hidden: the cells of it that the
 * window's left edge cut.
 *
 * What the user gets: one character of a row is drawn in the cells the walk
 * of the row counted for it, the same on the painter with syntax colours and
 * the one without.  A unit the left edge cut shows blanks in the cells the
 * window still has of it and never a byte of the character, so a window
 * scrolled into the middle of a wide letter shows the letter's place and not
 * half of its bytes; a tab shows blanks up to its stop, and stops at the
 * window's last text column rather than paint over the scroll bar.
 * Return: the cells painted, or E_PR_ROW_ENDS when the row ends here.
 */
int e_pr_row_unit(FENSTER *f, int y, int j, const WpeRowUnit *u, int hidden,
                  int frb)
{
 int sx = f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1;
 int sy = y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1;
 int last = f->a.x + NUM_COLS_ON_SCREEN - 1;

 if (hidden > 0 || u->kind == WPE_UNIT_TAB)
  return e_put_blank_cells(sx, sy, u->cells - hidden, last, frb);
 if (u->kind == WPE_UNIT_CONTROL)
 {
  e_pr_char(sx, sy, '^', frb);
  if (j + 1 >= COL_NUM_ON_SCREEN_RIGHT)
   return E_PR_ROW_ENDS;
  e_pr_char(sx + 1, sy, u->ch + WPE_SHOWN_CTRL_FLIP, frb);
  return u->cells;
 }
 if (u->kind == WPE_UNIT_CLUSTER)
  return 1 + e_put_cluster_cell(sx, sy, &u->cluster, frb,
                                j + 1 < COL_NUM_ON_SCREEN_RIGHT);
 if (u->kind == WPE_UNIT_ESCAPE)
 {
  int k;

  for (k = 0; k < u->cells; k++)
  {
   if (j + k >= COL_NUM_ON_SCREEN_RIGHT)
    return E_PR_ROW_ENDS;
   e_pr_char(sx + k, sy, (unsigned char)u->shown.text[k], frb);
  }
  return u->cells;
 }
 if (u->kind == WPE_UNIT_BROKEN)
 {
  e_pr_char(sx, sy, '?', frb);
  return 1;
 }
 e_pr_char(sx, sy, u->ch, frb);
 return 1;
}

/**
 * e_empty_row_mark - The colour the mark of an empty row takes, or 0.
 * @s: the window's screen; @y: the row; @breakpoint: a breakpoint is on it;
 * @hollow: that breakpoint is not confirmed yet; @rowlen: the row's length.
 *
 * What the user gets: a breakpoint or the current-line mark on an empty
 * line is seen.  The bar of a mark is painted over the characters of a row,
 * and an empty row has none, so the mark takes the row's first cell.
 * Return: the colour, or 0 when the row is not empty or carries no mark.
 */
int e_empty_row_mark(SCHIRM *s, int y, int breakpoint, int hollow, int rowlen)
{
 if (rowlen != 0)
  return(0);
 if (y == s->da.y && s->de.x > s->da.x)
  return(s->fb->dy.fb);
 if (breakpoint && hollow)
  return(s->fb->du.fb);
 if (breakpoint)
  return(s->fb->db.fb);
 return(0);
}

/**
 * e_pr_empty_row_cell - Paint the one cell of an empty row's mark.
 * @sx, @sy: the cell on the screen; @mark: the colour (e_empty_row_mark);
 * @endmark: the end-of-line sign is shown in this cell; @ends_line: that
 * sign is the one for a line that ends (PWR) and not a soft one (PNL).
 */
void e_pr_empty_row_cell(int sx, int sy, int mark, int endmark, int ends_line)
{
 int glyph = ' ';

 if (endmark)
  glyph = ends_line ? PWR : PNL;
 e_pr_char(sx, sy, glyph, mark);
}

#ifdef WPE_AI
/**
 * e_pr_row_lead - Paint the mark that heads a row of the assistant's pane that goes on a line.
 * @f: the window; @y: the buffer line; @lead: the cells of the mark (0: none); @frb: its colour.
 *
 * What the user gets: a row that continues a line is told from one the editor wrote by a bar in its first
 * cell, on every backend (the one painter draws them all).  The row's text starts after the mark.
 */
static void e_pr_row_lead(FENSTER *f, int y, int lead, int frb)
{
 int k, sx = f->a.x + 1, sy = y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1;

 for (k = 0; k < lead; k++)
  e_pr_char(sx + k, sy, k == 0 ? WPE_AI_PANE_LEAD_GLYPH : ' ', frb);
}
#endif

/*   write a line (screen content)     */
void e_pr_line(int y, FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 SCHIRM *s = e_window_screen(f);
 int i, j, frb;
 /* The cells of the unit at the window's left edge that the edge hides: the
    walk starts at that unit and paints those cells as blanks. */
 int cut = 0;
 int hidden, painted;
 WpeRowUnit u;
 int answers = wpe_asktext_row_begins(f, y, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1);
 /* The colour this line's plain text paints in: the editor text entry, or
    in the AI pane the entry of the role that wrote the line. */
 int text_frb = s->fb->et.fb;
#ifdef DEBUGGER
 int fsw = 0;
 int hollow = 0;   /* the breakpoint on this line is not confirmed yet */
 int emark = 0;    /* the colour of the mark of this line when it is empty */
 int j0 = 0;       /* the cell where an empty line's mark goes */
 int endmark = 0;  /* the end-of-line sign is drawn in that cell */
 /* Inline LSP decorations in the plain (syntax-off) painter, mirroring
    e_pr_c_line: recolor cells inside a problem's range (errors red, warnings
    amber) or a document-highlight span.  e_lsp_decor_active_for gates per line;
    both are no-ops unless a language server is attached to f, so help/non-source
    windows are unaffected. */
 extern int e_lsp_decor_active_for(FENSTER *f);
 extern int e_lsp_decor_attr_at(const BUFFER *b, SCHIRM *s, int y, int x, int base);
 int diag_on = e_lsp_decor_active_for(f);
#endif
#ifdef WPE_AI
 int lead = wpe_ai_pane_row_lead(f, y);   /* the cells of the mark at the head of a row that goes on a line */
 text_frb = wpe_ai_pane_line_attr(f, y, text_frb);
 e_pr_row_lead(f, y, lead, wpe_ai_pane_lead_attr(f, text_frb));
#else
 int lead = 0;
#endif

 i = wpe_row_edge(b, y, NUM_COLS_OFF_SCREEN_LEFT, f->ed->tabn, &cut);
#ifdef DEBUGGER
 for (j = 1; j <= s->brp[0]; j++)
  if (s->brp[j] == y) {  fsw = 1;  break;  }
 if (fsw)
  hollow = e_d_brk_drawn_hollow(f, y + 1);
 for (j = NUM_COLS_OFF_SCREEN_LEFT + lead; i < wpe_row_len(b, y) && j < COL_NUM_ON_SCREEN_RIGHT; i++, j++)
 {
  if (y == s->da.y && i >= s->da.x && i < s->de.x )
   frb = s->fb->dy.fb;
  else if (fsw && hollow) frb = s->fb->du.fb;
  else if (fsw) frb = s->fb->db.fb;
/*	else if( (i == s->pt[0].x && y == s->pt[0].y) || (i == s->pt[1].x && y == s->pt[1].y)  */
  else if (e_buffer_find_covers(s, y, i))
   frb = s->fb->ek.fb;
#else
 for (j = NUM_COLS_OFF_SCREEN_LEFT + lead; i < wpe_row_len(b, y) && j < COL_NUM_ON_SCREEN_RIGHT; i++, j++)
 {
  if (e_buffer_find_covers(s, y, i))
   frb = s->fb->ek.fb;
#endif
/*	if( (i == s->pt[0].x && y == s->pt[0].y) || (i == s->pt[1].x && y == s->pt[1].y)  
         || (i == s->pt[2].x && y == s->pt[2].y) || (i == s->pt[3].x && y == s->pt[3].y)  
         || (i == s->pt[4].x && y == s->pt[4].y) || (i == s->pt[5].x && y == s->pt[5].y)  
         || (i == s->pt[6].x && y == s->pt[6].y) || (i == s->pt[7].x && y == s->pt[7].y)  
         || (i == s->pt[8].x && y == s->pt[8].y) || (i == s->pt[9].x && y == s->pt[9].y))
            frb = s->fb->ek.fb;
*/
  else if ((y < s->mark_end.y && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) ||
    (y == s->mark_end.y && i < s->mark_end.x && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) )
   frb = s->fb->ez.fb;
  else
   frb = text_frb;
#ifdef DEBUGGER
  if (diag_on)
   frb = e_lsp_decor_attr_at(b, s, y, i, frb);  /* recolor LSP problem/highlight cells */
#endif

  /* Only the unit at the window's left edge can be cut by it, so the count
     is taken once and the walk goes on from its own cells. */
  hidden = cut;
  cut = 0;
  if (f->dtmd == DTMD_HELP)
  {
   int mark = wpe_row_byte(b, y, i);

   if (mark == HBG || mark == HFB || mark == HHD || mark == HBB)
   {
    e_pr_help_link(f, y, &i, &j);
    continue;
   }
   else if (mark == HFE)
   {
    e_pr_help_end_page(f, y, j);
    return;
   }
   else if (mark == HNF)
   {
    e_pr_help_file_link(f, y, frb, &i, &j);
    continue;
   }
   else if (mark == HED) {  j--;  continue;  }
  }
  wpe_row_unit_at(b, y, i, j - hidden - lead, f->ed->tabn, &u);
  painted = e_pr_row_unit(f, y, j, &u, hidden, frb);
  if (painted == E_PR_ROW_ENDS)
   return;
  if (answers && u.bytes == 1 && painted == 1)
   wpe_asktext_cell(i, f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1);
  i += u.bytes - 1;   /* the loop's own step takes the unit's first byte */
  j += painted - 1;   /* and its first cell */
 }

#ifdef DEBUGGER
 emark = e_empty_row_mark(s, y, fsw, hollow, wpe_row_len(b, y));
 j0 = j;
#endif
 if ((i == wpe_row_len(b, y)) && (f->ed->edopt & ED_SHOW_ENDMARKS) &&
   (DTMD_ISMARKABLE(f->dtmd)) && (j < COL_NUM_ON_SCREEN_RIGHT) &&
   !wpe_row_ends_before_edge(b, y, NUM_COLS_OFF_SCREEN_LEFT, f->ed->tabn))
 {
  if ((y < s->mark_end.y && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) ||
    (y == s->mark_end.y && i < s->mark_end.x && ( y > s->mark_begin.y ||
    (y == s->mark_begin.y && i >= s->mark_begin.x) ) ) )
  {
   if (wpe_row_ends_line(b, y))
    e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
      PWR, s->fb->ez.fb);
   else
    e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
      PNL, s->fb->ez.fb);
  }
  else
  {
   if (wpe_row_ends_line(b, y))
    e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
      PWR, s->fb->et.fb);
   else
    e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
      PNL, s->fb->et.fb);
  }
  j++;
 }
#ifdef DEBUGGER
 endmark = j > j0;
#endif

#ifdef DEBUGGER
 /* End-of-line LSP inlay hints, when the file has no syntax highlighting (this
    plain painter); the syntax painter e_pr_c_line hooks the same helper. */
 if (i == wpe_row_len(b, y))
 {
  extern void e_pr_inlay_eol(FENSTER *f, int y, int *jp, int frb);
  e_pr_inlay_eol(f, y, &j, s->fb->et.fb);
 }
#endif
 for (; j < COL_NUM_ON_SCREEN_RIGHT; j++)
  e_pr_char(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j + 1, y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1,
    ' ', s->fb->et.fb);
#ifdef DEBUGGER
 if (emark && j0 < COL_NUM_ON_SCREEN_RIGHT)
  e_pr_empty_row_cell(f->a.x - NUM_COLS_OFF_SCREEN_LEFT + j0 + 1,
    y - NUM_LINES_OFF_SCREEN_TOP + f->a.y + 1, emark, endmark, wpe_row_ends_line(b, y));
#endif
}

/*   draw standard-box frame  */
static void e_draw_titlebar_buttons(int xa, int ya, int xe, int frb, int fes)
{
 /* Borland message/dialog boxes (TDialog) carried ONLY a close box, never a
    zoom/maximize box: a popup is fixed-size, so maximizing it is meaningless.
    Draw just the close glyph at xe-2 (modernized to the top-right corner);
    the cells that used to hold the maximize glyph are left as the title-bar
    frame line already painted by e_std_rahmen.  Clicking this [X] dismisses
    the popup (handled in e_opt_mouse / e_error), the same as pressing Esc.
    Document windows keep their zoom box -- that is drawn by
    e_draw_window_buttons, not here. */
 (void) xa;
 (void) frb;
 e_pr_char(xe-2, ya, 0x2715, fes);
}

/* e_draw_dialog_close_button - paint ONLY the close [X] on a dialog title bar.
   File-manager pickers (Open, Save As, search dialogs) are fixed-size like a
   Borland TDialog: a maximize/zoom box is meaningless there, so we draw the
   close glyph at the top-right (xe-2) and leave the maximize cell (xe-4) as the
   plain frame line already painted by e_std_rahmen.  The click is hit-tested in
   WpeMngMouseInFileManager (e_hit_close_button) and dismisses the dialog. */
static void e_draw_dialog_close_button(FENSTER *f)
{
 if (WpeIsXwin())
  e_pr_char(f->e.x-2, f->a.y, 0x2715, f->fb->er.fb);
 else
  e_pr_char(f->e.x-2, f->a.y, 0x2715, f->fb->es.fb);
}

static void e_clear_titlebar_buttons(FENSTER *f)
{
 /* Overwrite the maximize/close button cells with the horizontal frame
    line (RD5), not the corner glyph (RD2), so the title bar reads as a
    clean border on modal pickers. The corner at f->e.x is drawn by
    e_std_rahmen and must be left untouched. */
 int i, frb = f->fb->nr.fb;
 for (i = f->e.x - 5; i <= f->e.x - 1; i++)
  e_pr_char(i, f->a.y, RD5, frb);
}

static void e_draw_window_buttons(FENSTER *f)
{
 if (WpeIsXwin())
 {
  int maximize_glyph = (f->zoom == 0) ? 0x25FB : 0x25A3;
  e_pr_char(f->e.x-4, f->a.y, maximize_glyph, f->fb->es.fb);
  e_pr_char(f->e.x-3, f->a.y, ' ', f->fb->er.fb);
  e_pr_char(f->e.x-2, f->a.y, 0x2715, f->fb->er.fb);
 }
 else
 {
  int maximize_glyph = (f->zoom == 0) ? 0x25A1 : 0x25A3;
  e_pr_char(f->e.x-5, f->a.y, ' ', f->fb->er.fb);
  e_pr_char(f->e.x-4, f->a.y, maximize_glyph, f->fb->es.fb);
  e_pr_char(f->e.x-3, f->a.y, ' ', f->fb->er.fb);
  e_pr_char(f->e.x-2, f->a.y, 0x2715, f->fb->es.fb);
 }
}

/**
 * e_frame_title_room - The cells a frame's title may take in its top row.
 * @xa/@xe: the frame's left and right columns; @has_number: whether the
 * window number is drawn in the row.
 *
 * What the user gets: a title never runs under the window number or the
 * buttons, on the terminal, X11 and Wayland alike.  The text starts at
 * xa + 7 and is followed by one blank; with a number that blank is the cell
 * before it, without one the room ends before the zoom button.
 * Return: the cells; 0 or less when the frame is too narrow for a title.
 */
int e_frame_title_room(int xa, int xe, int has_number)
{
 int last = xe - FRAME_BUTTONS_COLS_FROM_E;

 if (has_number)
  last = xe - FRAME_NUMBER_COLS_FROM_E;
 return last - 1 - (xa + FRAME_TITLE_FIRST_COL);
}

/**
 * e_frame_title_column - Where a title of @cells cells starts in a room.
 * @room: from e_frame_title_room.
 *
 * What the user gets: a title that fits is centred over the frame, moved
 * left when its end would pass the room's end; one that fills the room
 * starts at the first title cell.
 */
static int e_frame_title_column(int xa, int xe, int room, int cells)
{
 int first = xa + FRAME_TITLE_FIRST_COL;
 int x = (xa + xe - cells) / 2;

 if (x < first)
  x = first;
 if (x + cells > first + room)
  x = first + room - cells;
 return x;
}

/**
 * e_frame_title_draw - Draw the title of a frame inside its room.
 * @col: the title's attribute.
 *
 * What the user gets: a title wider than the room is cut at a whole
 * character with the editor's mark, a letter above ASCII or a wide character
 * is drawn whole, and no control byte of a name reaches the screen.
 */
static void e_frame_title_draw(int xa, int ya, int xe, const char *name, int col,
  int has_number)
{
 int room = e_frame_title_room(xa, xe, has_number);
 size_t size;
 char *shown;
 WpeFit fit;

 if (room < FRAME_TITLE_MIN_ROOM)
  return;
 size = WPE_FIT_SIZE(room);
 shown = (char *)WpeMalloc(size);
 if (shown == NULL)
  return;
 fit = wpe_fit_start(shown, size, name, room);
 e_pr_text(e_frame_title_column(xa, xe, room, fit.cells), ya, shown, col, 0,
           FRAME_TITLE_NO_HOT, col);
 WpeFree(shown);
}

void e_std_rahmen(int xa, int ya, int xe, int ye, const char *name, int sw, int frb,
  int fes)
{
 e_frame_draw(xa, ya, xe, ye, name, sw, frb, fes, 0);
}

/**
 * e_frame_draw - Draw a frame with its title; e_std_rahmen for a frame with
 * no window number, e_ed_rahmen for a window that has one.
 * @has_number: whether the caller draws the window number in the top row,
 * which takes room from the title.
 */
static void e_frame_draw(int xa, int ya, int xe, int ye, const char *name, int sw,
  int frb, int fes, int has_number)
{
 int i, hfrb;
 char rhm[2][6];

 hfrb = (g_rahmen_hdr_frb >= 0) ? g_rahmen_hdr_frb : frb;
   
 rhm[0][0] = RE1; rhm[0][1] = RE2; rhm[0][2] = RE3; rhm[0][3] = RE4;
 rhm[0][4] = RE5; rhm[0][5] = RE6; rhm[1][0] = RD1; rhm[1][1] = RD2;
 rhm[1][2] = RD3; rhm[1][3] = RD4; rhm[1][4] = RD5; rhm[1][5] = RD6;
 for (i = xa + 1; i < xe; i++)
 {
  e_pr_char(i, ya, rhm[sw][4], frb);
  e_pr_char(i, ye, rhm[sw][4], frb);
 }
 for (i = ya + 1; i < ye; i++)
 {
  e_pr_char(xa, i, rhm[sw][5], frb);
  e_pr_char(xe, i, rhm[sw][5], frb);
 }
 e_pr_char(xa, ya, rhm[sw][0], frb);
 e_pr_char(xa, ye, rhm[sw][2], frb);
 e_pr_char(xe, ya, rhm[sw][1], frb);
 e_pr_char(xe, ye, rhm[sw][3], frb);

 if (name && xe - xa > 6)
  e_frame_title_draw(xa, ya, xe, name, hfrb, has_number);
 if (sw != 0)
  e_draw_titlebar_buttons(xa, ya, xe, frb, fes);
}

struct dirfile *e_add_df(char *str, struct dirfile *df)
{
   int i, n;
   char *tmp;

   if (df == NULL)
   {  df = MALLOC(sizeof(struct dirfile));
      df->anz = 0;
      df->name = MALLOC(sizeof(char*));
   }
   for(n = 0; n < df->anz && *df->name[n] && strcmp(df->name[n], str); n++);
   if(n == df->anz)
   {  if(df->anz == MAXSVSTR - 1) FREE(df->name[df->anz-1]);
      else
      {  df->anz++;
	 df->name = REALLOC(df->name, df->anz * sizeof(char*));
      }
      for(i = df->anz-1; i > 0; i--) df->name[i] = df->name[i-1];
      df->name[0] = MALLOC((strlen(str)+1) * sizeof(char));
      strcpy(df->name[0], str);
   }
   else
   {  tmp = df->name[n];
      for(i = n; i > 0; i--) df->name[i] = df->name[i-1];
      if(!tmp[0])
      {  FREE(tmp);
	 df->name[0] = MALLOC((strlen(str) + 1) * sizeof(char));
	 strcpy(df->name[0], str);
      }
      else df->name[0] = tmp;
   }
   return(df);
}

int e_sv_window(int xa, int ya, int *n, struct dirfile *df, FENSTER *f)
{
 ECNT *cn = f->ed;
 int ret, ye = ya + 6;
 int xe = xa +21;
 FLWND *fw = MALLOC(sizeof(FLWND));

 if ((f = (FENSTER *) MALLOC(sizeof(FENSTER))) == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
 wpe_write_identity_forget(&f->file_id);
 wpe_write_copies_forget(&f->copies);
 wpe_write_window_state_forget(f);
 e_window_held_forget(f);    /* the kind's owner makes its block on first hold */
 if (xe > MAXSCOL-3) {  xe = MAXSCOL - 3;  xa = xe - 21;  }
 if (ye > MAXSLNS-3) {  ye = MAXSLNS - 3;  ya = ye - 6;  }
 f->fb = cn->fb;
 f->a = e_set_pnt(xa, ya);
 f->e = e_set_pnt(xe, ye);
 f->dtmd = DTMD_FILEDROPDOWN;
 f->zoom = 0;
 f->placed_by_user = 0;
 f->ed = cn;
 f->c_sw = NULL;
 f->c_st = NULL;
 f->fd.dirct = NULL;
 f->winnum = -1;
 f->datnam = "";
 if (!(f->pic = e_ed_kst(f, NULL, 1)))
 {  e_error(e_msg[ERR_LOWMEM], 0, f->fb);  return(0);  }
 /* The dropdown holds its rows and belongs to this box: it is never pushed
    on the window stack, so no key loop is ever chosen for it. */
 if (!e_window_hold_dropdown(f, fw))
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
 fw->mxa = xa; fw->mxe = xe; fw->mya = ya; fw->mye = ye;
 fw->xa = xa+1; fw->xe = xe; fw->ya = ya+1; fw->ye = ye;
 fw->df = df; fw->names = NULL; fw->srcha = 0; fw->f = f;
 fw->nf = fw->ia = fw->ja = 0;
 do
 {
  ret = e_file_window(0, fw, f->fb->er.fb, f->fb->ez.fb);
#if MOUSE
  if (ret < 0) ret = e_rahmen_mouse(f);
#endif
  if (wpe_binding_action(ret, wpe_binding_style(f->ed->edopt),
                         WPE_CTX_DIALOG_MOVE) == WPE_ACT_SIZE_MOVE)
   e_size_move(f);
 } while(ret != WPE_CR && ret != WPE_ESC);
 *n = fw->nf;
 e_close_view(f->pic, 1);
 (void)e_window_release_list(f);   /* the window holds nothing while it goes */
 FREE(fw);
 e_window_discard(f);
 return(ret);
}

/**
 * e_schr_lst_pick - Put the history entry the user picked into the field.
 * @str: the field's text, room for @len bytes and a terminator;
 * @len: the field's capacity; @pick: the entry from the list.
 *
 * The lists are shared by several fields (the folder list by the file
 * manager, Find and Grep), and an entry typed into a roomier one can be
 * longer than this field.  Such an entry is left in the list and the field
 * keeps its text, with the status row saying it is full, instead of the
 * entry running past the field's buffer or being cut.
 */
static void e_schr_lst_pick(char *str, int len, const char *pick)
{
   if (strlen(pick) > (size_t)len)
   {
      e_input_limit_say(len);
      return;
   }
   if (wpe_field_take(pick, str, (size_t)len + 1) != 0)
      str[0] = '\0';
   e_field_note_edit();             /* taking an earlier entry is the user's edit */
}

int e_schr_lst_wsv(char *str, int xa, int ya, int n, int len, int ft,
  int fz, struct dirfile **df, FENSTER *f, WpeFieldMemory *m)
{
#if MOUSE
   extern struct mouse e_mouse;
#endif
   int ret, num;
   do
   {  *df = e_add_df(str, *df);
#ifndef NEWSTYLE
      ret = e_schreib_leiste_lines(str, xa, ya, n-4, len, ft, fz, 0, m);
#else
      ret = e_schreib_leiste_lines(str, xa, ya, n-3, len, ft, fz, 0, m);
#endif
#if MOUSE
      if(ret < 0 && e_mouse.y == ya && e_mouse.x >= xa+n-3
				&& e_mouse.x <= xa+n-1) ret = CDO;
#endif
      if (ret == CDO && e_sv_window(xa+n, ya, &num, *df, f) == WPE_CR)
          e_schr_lst_pick(str, len, (*df)->name[num]);
   }  while(ret == CDO);
   return(ret);
}

int e_schr_nchar_wsv(char *str, int x, int y, int n, int max, int col,
  int csw)
#ifdef NEWSTYLE
{
 e_pr_char(x+max-3, y, ' ', csw);
 e_pr_char(x+max-2, y, WSW, csw);
 e_pr_char(x+max-1, y, ' ', csw);
 e_make_xrect(x+max-3, y, x+max-1, y, 0);
 return(e_schr_nchar(str, x, y, n, max-3, col));
}
#else
{
#if !defined(NO_XWINDOWS)
 int swcol = (e_gt_col(x+max, y) / 16) * 16;
 if (WpeIsXwin())
 {
  e_pr_char(x+max, y, SCR, swcol);
  e_pr_char(x+max, y+1, SCD, swcol);
  e_pr_char(x+max-1, y+1, SCD, swcol);
  e_pr_char(x+max-2, y+1, SCD, swcol);
 }
#endif
 e_pr_char(x+max-3, y, ' ', csw);
 e_pr_char(x+max-2, y, WSW, csw);
 e_pr_char(x+max-1, y, ' ', csw);
 return(e_schr_nchar(str, x, y, n, max-4, col));
}
#endif

#define E_OPT_SEC_FRAME_COLS 4
#define E_OPT_SEC_FRAME_ROWS 2
#define E_OPT_SEC_TEXT_LEFT 2
#define E_OPT_SEC_TEXT_TOP 1

typedef struct
{
 int num;
 int n;
 int nold;
 int sw;
 int first;            /* the first choice drawn: the screen may cut the frame below the others */
 OPTK *opt;
 FENSTER *f;
} E_OPT_SEC_BOX;

/**
 * e_opt_sec_rows - How many choices the frame shows now.
 * @box: the placed section box.
 */
static int e_opt_sec_rows(const WpeBox *box)
{
 int rows = box->at.bx_bottom - box->at.bx_top - 1;

 return(rows > 0 ? rows : 1);
}

/**
 * e_opt_sec_follow - Scroll the choices so the selected one is on the screen.
 * @s: the choices; @box: the placed section box.
 * Return: 1 when the first choice drawn changed.
 *
 * What the user gets: in a list the screen cuts, the selection is always on the screen, so what he changes
 * or removes is what he sees.
 */
static int e_opt_sec_follow(E_OPT_SEC_BOX *s, const WpeBox *box)
{
 int rows = e_opt_sec_rows(box), first = s->first;

 if (s->n < first)
  first = s->n;
 if (s->n >= first + rows)
  first = s->n - rows + 1;
 if (first > s->num - rows)
  first = s->num > rows ? s->num - rows : 0;
 if (first < 0)
  first = 0;
 if (first == s->first)
  return(0);
 s->first = first;
 return(1);
}

/**
 * e_opt_sec_paint_row - Paint one section choice at the owner's coordinates.
 * @s: the choices and their colours; @box: the placed section box.
 * @i: the choice; @selected: whether it has the cursor.
 *
 * The owner can move the whole box when the screen narrows.  Reading its
 * current rectangle here keeps every choice inside the frame the user sees.
 */
static void e_opt_sec_paint_row(E_OPT_SEC_BOX *s, WpeBox *box, int i,
                                int selected)
{
 int text_colour = s->f->fb->mt.fb;
 int hotkey_colour = s->f->fb->ms.fb;

 if (i < s->first || i - s->first >= e_opt_sec_rows(box))
  return;                                   /* a choice the screen has no row for */
 if (selected)
 {
  text_colour = s->f->fb->mz.fb;
  hotkey_colour = s->f->fb->mz.fb;
 }
 e_pr_str_wsd(box->at.bx_left + E_OPT_SEC_TEXT_LEFT,
              box->at.bx_top + i - s->first + E_OPT_SEC_TEXT_TOP, s->opt[i].t,
              text_colour, s->opt[i].x, 1, hotkey_colour,
              box->at.bx_left + 1, box->at.bx_right - 1);
}

/**
 * e_opt_sec_draw - Draw the section frame and all of its choices.
 * @box: the section box, placed by the layout owner.
 *
 * A resize redraws the complete box rather than restoring cells saved for
 * the old screen, so no choice disappears when its original corner no longer
 * fits.  Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_opt_sec_draw(WpeBox *box)
{
 E_OPT_SEC_BOX *s = box->self;
 int i;

 if (wpe_box_frame(box, NULL, s->f->fb->nr.fb, s->f->fb->nt.fb,
                   s->f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 e_opt_sec_follow(s, box);
 for (i = 0; i < s->num; i++)
 {
  int selected = s->nold == s->n && i == s->n;

  e_opt_sec_paint_row(s, box, i, selected);
 }
 return WPE_BOX_DRAWN;
}

/**
 * e_opt_sec_init - Give a section box its size, corner and draw hook.
 * @box: receives the box; @s: its choices; @xa: @ya: its requested corner.
 * @max: the longest choice.
 *
 * The requested corner is the one the caller has always used.  The owner
 * moves it left or up only as far as needed to keep the complete box visible.
 */
static void e_opt_sec_init(WpeBox *box, E_OPT_SEC_BOX *s, int xa, int ya,
                           int max)
{
 memset(box, 0, sizeof *box);
 box->what = "the section box";
 box->self = s;
 box->draw = e_opt_sec_draw;
 box->place.anchor = WPE_BOX_HINTED;
 box->place.w = max + E_OPT_SEC_FRAME_COLS;
 box->place.h = s->num + E_OPT_SEC_FRAME_ROWS;
 box->place.x_hint = xa;
 box->place.y_hint = ya;
}

/**
 * e_opt_sec_close - Put back the section box's background and leave the stack.
 * @box: the box; @sw: whether its caller asked for the background to be kept.
 */
static void e_opt_sec_close(WpeBox *box, int sw)
{
 if (sw == 1 && box->pic != NULL)
  e_close_view(box->pic, 1);
 box->pic = NULL;
 wpe_box_close(box);
}

/**
 * e_opt_sec_box - Choose an entry from a small box at a requested corner.
 *
 * The layout owner keeps the box and its choices on the screen through a
 * resize.  Return: the chosen index, -1 for Escape or a box closed by the
 * resize, or -2 when its frame could not be allocated.
 */
int e_opt_sec_box(int xa, int ya, int num, OPTK *opt, FENSTER *f, int sw)
{
 E_OPT_SEC_BOX s;
 WpeBox box;
 int n, max = 0, i, c = 0;

 s.num = num;
 s.n = 0;
 s.nold = 1;
 s.first = 0;
 s.sw = sw;
 s.opt = opt;
 s.f = f;
 for (i = 0; i < num; i++)
 {
  n = strlen(opt[i].t);
  if (n > max)
   max = n;
 }
 e_opt_sec_init(&box, &s, xa, ya, max);
 if (wpe_box_open(&box) != WPE_BOX_DRAWN)
 {
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return -2;
 }
#if  MOUSE
 e_hold_until_release("a click that opened a choice box");
#endif
 while (c != WPE_ESC && c != WPE_CR)
 {
  if (s.nold != s.n)
  {
   if (e_opt_sec_follow(&s, &box))       /* the choices scrolled: all of them are drawn again */
    for (i = 0; i < num; i++)
     e_opt_sec_paint_row(&s, &box, i, 0);
   e_opt_sec_paint_row(&s, &box, s.nold, 0);
   e_opt_sec_paint_row(&s, &box, s.n, 1);
   s.nold = s.n;
  }
#if  MOUSE
  c = e_toupper(wpe_paint_modal_getch());
  if (c == -1)
   c = e_m2_mouse(box.at.bx_left, box.at.bx_top, box.at.bx_right,
                  box.at.bx_bottom, opt + s.first);
#else
  c = e_toupper(wpe_paint_modal_getch());
#endif
  if (c == WPE_RESIZE)
  {
   if (box.open == WPE_BOX_GONE_OPEN)
   {
    e_opt_sec_close(&box, sw);
    return -1;
   }
   s.nold = s.n;
   continue;
  }
  for (i = 0; i < num; i++)
  {
   if (c == opt[i].o)
   {
    c = WPE_CR;
    s.n = i;
    break;
   }
  }
  if (i > num + 1)
   c = WPE_ESC;
  else if (c == CUP || c == CtrlP)
   s.n = s.n > 0 ? s.n - 1 : num - 1;
  else if (c == CDO || c == CtrlN)
   s.n = s.n < num - 1 ? s.n + 1 : 0;
  else if (c == POS1 || c == CtrlA)
   s.n = 0;
  else if (c == ENDE || c == CtrlE)
   s.n = num - 1;
 }
 e_opt_sec_close(&box, sw);
 return c == WPE_ESC ? -1 : s.n;
}

struct dirfile *e_make_win_list(FENSTER *f)
{
 int i;
 struct dirfile *df;

 if (!(df = MALLOC(sizeof(struct dirfile)))) return(NULL);
 df->anz = f->ed->mxedt;
 if (!(df->name = MALLOC(df->anz * sizeof(char *))))
 {
  FREE(df);
  return(NULL);
 }
 for (i = 0; i < df->anz; i++)
 {
  if (f->ed->f[df->anz-i]->datnam)
  {
   if (!(df->name[i] =
     MALLOC((strlen(f->ed->f[df->anz-i]->datnam)+1) * sizeof(char))))
   {
    df->anz = i;
    freedf(df);
    return(NULL);
   }
   else strcpy(df->name[i], f->ed->f[df->anz-i]->datnam);
  }
  else
  {
   if (!(df->name[i] = MALLOC(sizeof(char))))
   {
    df->anz = i;
    freedf(df);
    return(NULL);
   }
   else *df->name[i] = '\0';
  }
 }
 return(df);
}

int e_list_all_win(FENSTER *f)
{
 int i;

 for (i = f->ed->mxedt; i > 0; i--)
  if (f->ed->f[i]->dtmd == DTMD_DATA &&
      e_window_list_kind(f->ed->f[i]) == WPE_LISTKIND_WINDOWS)
  {
   e_switch_window(f->ed->edt[i], f);
   return(0);
  }
 return(e_data_first(WPE_LISTKIND_WINDOWS, f->ed, NULL));
}

#ifdef NEWSTYLE
/* The window-frame extension plane (extbyte) is exactly MAXSCOL*MAXSLNS bytes.
   A bottom-bar label or a window frame can legitimately be asked to draw one
   column or row past the grid after a resize (e.g. e_pr_uul's last visible
   button ends at the next button's x-1, which can equal MAXSCOL once the grid
   shrinks); an unchecked extbyte write there runs off the end of the plane and
   corrupts the heap.  These two helpers own the "stay inside the plane"
   invariant so every e_make_xrect caller is safe -- an off-grid cell is simply
   not part of any frame and is skipped. */
static void e_extbyte_or(int x, int y, int bits)
{
 if (extbyte && x >= 0 && x < MAXSCOL && y >= 0 && y < MAXSLNS)
  *(extbyte + y * MAXSCOL + x) |= bits;
}
static void e_extbyte_clear(int x, int y)
{
 if (extbyte && x >= 0 && x < MAXSCOL && y >= 0 && y < MAXSLNS)
  *(extbyte + y * MAXSCOL + x) = 0;
}

/**
 * e_drop_outlines - Take the outlines off a run of cells of one row.
 * @x, @y: the first cell; @cells: how many.
 */
void e_drop_outlines(int x, int y, int cells)
{
 int i;

 for (i = 0; i < cells; i++)
  e_extbyte_clear(x + i, y);
}

int e_make_xrect_abs(int xa, int ya, int xe, int ye, int sw)
{
 int j;

 for (j = xa; j <= xe; j++)
 {
  e_extbyte_clear(j, ya);
  e_extbyte_clear(j, ye);
 }
 for (j = ya; j <= ye; j++)
 {
  e_extbyte_clear(xa, j);
  e_extbyte_clear(xe, j);
 }
 return(e_make_xrect(xa, ya, xe, ye, sw));
}

int e_make_xrect(int xa, int ya, int xe, int ye, int sw)
{
 int j;

 if (sw & 2)
 {
  sw = (sw & 1) ? 16 : 0;
  for (j = xa+1; j < xe; j++)
  {
   e_extbyte_or(j, ya, sw | 4);
   e_extbyte_or(j, ye, sw | 1);
  }
  for (j = ya+1; j < ye; j++)
  {
   e_extbyte_or(xa, j, sw | 2);
   e_extbyte_or(xe, j, sw | 8);
  }
 }
 else
 {
  sw = (sw & 1) ? 16 : 0;
  for (j = xa; j <= xe; j++)
  {
   e_extbyte_or(j, ya, sw | 1);
   e_extbyte_or(j, ye, sw | 4);
  }
  for (j = ya; j <= ye; j++)
  {
   e_extbyte_or(xa, j, sw | 8);
   e_extbyte_or(xe, j, sw | 2);
  }
 }
 return(j);
}

int e_make_xr_rahmen(int xa, int ya, int xe, int ye, int sw)
{
 if (!sw)
 {
  e_make_xrect(xa, ya, xe, ye, 0);
  e_make_xrect(xa, ya, xe, ye, 2);
 }
 else
 {
  e_make_xrect(xa+1, ya, xe-1, ya, 0);
  e_make_xrect(xa+1, ye, xe-1, ye, 0);
  e_make_xrect(xa, ya+1, xa, ye-1, 0);
  e_make_xrect(xe, ya+1, xe, ye-1, 0);
  e_make_xrect(xa, ya, xa, ya, 0);
  e_make_xrect(xe, ya, xe, ya, 0);
  e_make_xrect(xe, ye, xe, ye, 0);
  e_make_xrect(xa, ye, xa, ye, 0);
 }
 return(sw);
}
#endif

