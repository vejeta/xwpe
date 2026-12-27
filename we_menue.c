/* we_menue.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_menurows.h"
#include "we_testdump.h"
#include "we_layout.h"

/**
 * WpeMenuGetch - Read one key for the menu bar or a dropdown.
 *
 * A test watching the editor's state learns from here that the key it
 * sends next picks a menu item, not text.
 * Return: the key, as wpe_paint_modal_getch gives it.
 */
static int WpeMenuGetch(void)
{
  int c;

  wpe_test_ctx_enter(WPE_TEST_CTX_MENU, NULL);
  c = wpe_paint_modal_getch();
  wpe_test_ctx_leave();
  return c;
}

/**
 * WpeMainmenuReadKey - Read the next key, or click, for the menu bar.
 *
 * While the bar waits for the user it owns the screen: a stop, a build's
 * end or a reply that comes meanwhile is shown once the bar has closed, so
 * the command picked from it acts on the editor the user was looking at.
 * On the empty desk the read is a panel's, so a notice or work that needs no
 * text window is served while the bar waits (WpeMainmenuServeDesk).
 * Return: the key; a click on the bar is turned into the key it stands for;
 * WPE_TOP_CHANGED when desk work is waiting.
 */
static int WpeMainmenuReadKey(void)
{
  int c;

  wpe_test_ctx_enter(WPE_TEST_CTX_MENU, NULL);
  c = wpe_paint_panel_getch();
  wpe_test_ctx_leave();

#if MOUSE
  if (c == -1)
    c = e_m1_mouse();
#endif
  return c;
}

/* The selected entry is a box beneath its dropdown, not a second screen owner. */
typedef struct
{
  FENSTER *f;
  int n;
  WpeBox box;
} WpeMainmenuBox;

/**
 * WpeMainmenuPlace - Give the selected bar entry its owner's placement rule.
 * @menu: the bar state, with the entry the user selected.
 *
 * The highlight includes the spacing up to the next entry, just as the
 * original bar did.  BAR_ENTRY keeps it on row zero and clips only when the
 * screen is too narrow to show the whole entry.
 */
static void WpeMainmenuPlace(WpeMainmenuBox *menu)
{
  extern int e_mn_men;
  extern OPT opt[];
  int left, right;

  if(menu->n == 0)
    left = 0;
  else
    left = opt[menu->n].x - e_mn_men;
  if(menu->n == MENOPT - 1)
    right = MAXSCOL - 1;
  else
    right = opt[menu->n + 1].x - e_mn_men - 1;
  menu->box.place.anchor = WPE_BOX_BAR_ENTRY;
  menu->box.place.x_hint = left;
  menu->box.place.w = right - left + 1;
  menu->box.place.h = 1;
}

/**
 * WpeMainmenuDraw - Paint the selected entry where the owner placed it.
 * @box: the bar-entry box.
 *
 * The owner calls this after the desk and before the dropdown on a resize, so
 * the user never loses sight of which menu the open dropdown belongs to.
 */
static WpeBoxDrawn WpeMainmenuDraw(WpeBox *box)
{
  extern OPT opt[];
  WpeMainmenuBox *menu = box->self;
  FENSTER *f = menu->f;
  int n = menu->n;

  e_pr_str_wsd(opt[n].x, box->at.bx_top, opt[n].t, f->fb->mz.fb, 0, 1,
               f->fb->mz.fb, box->at.bx_left, box->at.bx_right);
  return WPE_BOX_DRAWN;
}

/**
 * WpeMainmenuPaintOrdinary - Return one entry to the bar's ordinary colours.
 * @f: the current window; @n: the entry.
 *
 * A highlight has no saved background of its own: the bar beneath it already
 * belongs to the desk.  This paints back exactly the entry and its spacing.
 */
static void WpeMainmenuPaintOrdinary(FENSTER *f, int n)
{
  extern int e_mn_men;
  extern OPT opt[];
  int left, right;

  if(n == 0)
    left = 0;
  else
    left = opt[n].x - e_mn_men;
  if(n == MENOPT - 1)
    right = MAXSCOL - 1;
  else
    right = opt[n + 1].x - e_mn_men - 1;
  e_pr_str_wsd(opt[n].x, 0, opt[n].t, f->fb->mt.fb, 0, 1,
               f->fb->ms.fb, left, right);
}

/**
 * WpeMainmenuBoxInit - Make the selected entry part of the owner's stack.
 * @menu: receives the bar state; @f: the current window; @n: the entry.
 *
 * S3 is settled by keeping the highlight as a real BAR_ENTRY: the owner's
 * outermost-first resize walk then repaints it before its dropdown, with no
 * separate bar-specific resize mechanism to keep in step.
 */
static void WpeMainmenuBoxInit(WpeMainmenuBox *menu, FENSTER *f, int n)
{
  memset(menu, 0, sizeof *menu);
  menu->f = f;
  menu->n = n;
  menu->box.what = "the menu bar highlight";
  menu->box.self = menu;
  menu->box.draw = WpeMainmenuDraw;
  WpeMainmenuPlace(menu);
}

/**
 * WpeMainmenuSelect - Move the owned highlight to another bar entry.
 * @menu: the bar state; @f: the current window; @n: the new entry.
 *
 * Selection changes happen while no dropdown is open.  Closing and reopening
 * this one-row box therefore preserves stack order and lets the one placement
 * function compute the new entry's extent.
 */
static void WpeMainmenuSelect(WpeMainmenuBox *menu, FENSTER *f, int n)
{
  if(menu->box.open != 0)
  {
    wpe_box_close(&menu->box);
    WpeMainmenuPaintOrdinary(menu->f, menu->n);
  }
  menu->f = f;
  menu->n = n;
  WpeMainmenuPlace(menu);
  wpe_box_open(&menu->box);
}

/**
 * WpeMainmenuClose - Remove the highlight and return the entry to the desk.
 * @menu: the bar state.
 */
static void WpeMainmenuClose(WpeMainmenuBox *menu)
{
  wpe_box_close(&menu->box);
  WpeMainmenuPaintOrdinary(menu->f, menu->n);
}

/**
 * WpeMainmenuServeDesk - Serve the work waiting for the empty desk.
 * @menu: the bar state; @cn: the editor's windows; @n: the selected entry.
 *
 * On the empty desk the bar's highlight is a box, which keeps the owner's turn
 * from running.  Before the bar reads, when a notice or work that needs no
 * text window waits, the highlight goes, the turn runs, and the same entry is
 * lit again.
 * Return: non-zero when the work put a window on top: the bar leaves and the
 * dispatcher enters that window.
 */
static int WpeMainmenuServeDesk(WpeMainmenuBox *menu, ECNT *cn, int n)
{
  if(e_window_top(cn) != NULL || !wpe_paint_desk_work_waits())
    return 0;
  WpeMainmenuClose(menu);
  (void)wpe_paint_turn();
  if(e_window_top(cn) != NULL)
    return 1;
  WpeMainmenuSelect(menu, cn->f[0], n);
  return 0;
}

/* main menu control bar */
int WpeHandleMainmenu(int n, FENSTER *f)
{
  int             i, c = 255, nold = n <= 0 ? 1 : n - 1;
  extern OPT      opt[];
  extern char    *e_hlp;
  ECNT           *cn = f->ed;
  int             count;
  MENU           *mainmenu;
  WpeMainmenuBox  menu;

  mainmenu = e_menu_build(f, &count);
  fk_cursor(0);
  if(n < 0)
    n = 0;
  else
    c = WPE_CR;

  /* check for valid n */
  if(n < 0 || n > MENOPT - 1)
    n = 0;
  WpeMainmenuBoxInit(&menu, f, n);

  /* go until the user leaves the main control bar */
  while(c != WPE_ESC)
  {

    f = cn->f[cn->mxedt];
    menu.f = f;
    if(e_menu_key_to_editor(f, c) == 0)
    {
      c = 0;
      break;
    }

    /* check for a menu shortcut */
    for(i = 0; i < MENOPT; i++)
      if(c == opt[i].s || c == opt[i].as)
      {
        n = i;
        c = WPE_CR;
      }

    /* if the selection is not the same as before do some drawing */
    if(nold != n)
    {
      WpeMainmenuSelect(&menu, f, n);
      /* store the selected menu option for later use */
      nold = n;
    }

    if(c == WPE_CR)
    {
      e_hlp = e_menu_help_line(n);
      /* Handle user interaction with the submenu.
         If the user moved to another main option, the function returns. */
      if(mainmenu[n].width != 0)
        c = WpeHandleSubmenu(opt[n].x + mainmenu[n].position, 1,
                             opt[n].x + mainmenu[n].width + mainmenu[n].position, 
                             mainmenu[n].no_of_items + 2, n, mainmenu[n].menuitems, f);
      if(c < MENOPT)
      {
        n = c;
        c = WPE_CR;
      }
      else if(c != WPE_ESC)
        c = 0;
    }
    else
    {
      e_hlp = e_menu_help_line(E_MENU_HELP_BAR);
      if(WpeMainmenuServeDesk(&menu, cn, n))
      {
        c = 0;
        break;
      }
      c = e_toupper(WpeMainmenuReadKey());
    }
    if(c == CDO || c == CtrlN)        /* down -> submenu open */
      c = WPE_CR;
    else if(c == CLE || c == CtrlB)   /* going left in the main menu */
      n--;
    else if(c == CRI || c == CtrlF)   /* going right in the main menu */
      n++;
    else if(c == POS1 || c == CtrlA)  /* most left in the main menu */
      n = 0;
    else if(c == ENDE || c == CtrlE)  /* most right in the main menu */
      n = MENOPT - 1;
    else if(c == AltX)                /* quit the whole business */
      c = e_quit(f);

    /* adjust the selected main menu */
    if(n < 0)
      n = MENOPT - 1;
    else if(n >= MENOPT)
      n = 0;
  }

  /* paint unselected the last selected main menu option */
  f = cn->f[cn->mxedt];
  menu.f = f;
  WpeMainmenuClose(&menu);

  /* free up the submenu structure */
  e_menu_free(mainmenu, count);

  fk_cursor(1);
  return(c);
}

/* A row whose hotkey is this is a divider: a blank or dashed line that
   separates two groups of rows and runs nothing. */
#define WPE_SUBMENU_NO_HOTKEY 0

/* What e_m2_mouse returns for a click on a divider row (that row's hotkey). */
#define WPE_SUBMENU_NO_KEY 0

/**
 * WpeSubmenuHangsFromBar - Does this dropdown belong to a menu-bar entry?
 * @nm: the bar index the dropdown was opened with.
 *
 * The top File/Edit/... menus do: Left and Right move to the neighbouring
 * menu and the Alt form of a row letter is the row's advertised shortcut
 * ("Go to Line  Alt G").  The assistant's Alt-A dropdown does not, and the
 * engine must not borrow either behaviour for it.
 */
static int WpeSubmenuHangsFromBar(int nm)
{
  return nm != WPE_SUBMENU_NO_BAR_MENU;
}

/**
 * WpeSubmenuRowSelectable - Can the highlight rest on row @i?
 * @fopt: the rows; @i: a row index.
 *
 * A divider is drawn like a row but is not one the user can pick, so the
 * arrow keys step over it and Enter and the mouse never run it.
 */
static int WpeSubmenuRowSelectable(OPTK *fopt, int i)
{
  return fopt[i].o != WPE_SUBMENU_NO_HOTKEY;
}

/* The stepping rule itself lives in we_menurows.c, where it is unit tested;
   this adapter answers its question from the engine's own rows. */
static int WpeSubmenuPick(const void *rows, int i)
{
  return WpeSubmenuRowSelectable((OPTK *)rows, i);
}

/**
 * WpeSubmenuStepRow - The next selectable row from @from in direction @step.
 * @fopt: the rows; @count: how many; @from: the current row; @step: +1 or -1.
 *
 * Wraps at both ends and steps over a divider (wpe_menu_step_row).  With no
 * selectable row at all the highlight stays where it is.
 */
static int WpeSubmenuStepRow(OPTK *fopt, int count, int from, int step)
{
  return wpe_menu_step_row(fopt, count, from, step, WpeSubmenuPick);
}

/**
 * WpeSubmenuFirstRow - The first selectable row (where Home and the open go).
 * @fopt: the rows; @count: how many.
 */
static int WpeSubmenuFirstRow(OPTK *fopt, int count)
{
  return wpe_menu_first_row(fopt, count, WpeSubmenuPick);
}

/**
 * WpeSubmenuLastRow - The last selectable row (where End goes).
 * @fopt: the rows; @count: how many.
 */
static int WpeSubmenuLastRow(OPTK *fopt, int count)
{
  return wpe_menu_last_row(fopt, count, WpeSubmenuPick);
}

/**
 * WpeSubmenuAltFormOf - The Alt-letter key a row's hotkey stands for.
 * @hk: the row's hotkey letter.
 * Return: the Alt code (AltG for 'g' or 'G'), or 0 when the hotkey is not a letter.
 */
static int WpeSubmenuAltFormOf(int hk)
{
  if(hk >= 'A' && hk <= 'Z')
    return e_tast_sim(hk - 'A' + 'a');
  if(hk >= 'a' && hk <= 'z')
    return e_tast_sim(hk);
  return 0;
}

/**
 * WpeSubmenuRowAltShortcut - The Alt form of a row letter, when it is a shortcut here.
 * @nm: the bar index the dropdown was opened with; @hk: the row's hotkey.
 *
 * A bar menu's row advertises its Alt form ("Go to Line  Alt G"), so Alt-G
 * runs it with the menu open.  A dropdown with no bar menu advertises a
 * prefix and a letter ("Alt-A g"), so its Alt form is no shortcut: 0 here.
 */
static int WpeSubmenuRowAltShortcut(int nm, int hk)
{
  if(WpeSubmenuHangsFromBar(nm))
    return WpeSubmenuAltFormOf(hk);
  return 0;
}

/**
 * WpeSubmenuKeyIsRowAltForm - Is @c the Alt form of one of this dropdown's letters?
 * @fopt: the rows; @count: how many; @c: the key read.
 *
 * Used for a dropdown with no bar menu: such a key (Alt-A while the Alt-A
 * menu is open, Alt-C, Alt-G, ...) is neither a row's shortcut nor an
 * editor command the user meant, so the dropdown keeps the keyboard and
 * stays as it is instead of running the prefix handler a second time.
 */
static int WpeSubmenuKeyIsRowAltForm(OPTK *fopt, int count, int c)
{
  int i;
  for(i = 0; i < count; i++)
    if(WpeSubmenuRowSelectable(fopt, i) && c == WpeSubmenuAltFormOf(fopt[i].o))
      return 1;
  return 0;
}

/**
 * WpeSubmenuKeyIsIgnored - Should the dropdown stay as it is on key @c?
 * @nm: the bar index the dropdown was opened with; @prefix: the key that
 * opened it (0 when none); @fopt, @count: the rows; @c: the key read.
 *
 * True for a click on a divider (it carries no key), and, in a dropdown with
 * no bar menu, for the prefix pressed again (Alt-Q with the Alt-Q menu open)
 * and for the Alt form of a row letter.  The user sees the dropdown
 * unchanged, the highlight where it was.
 */
static int WpeSubmenuKeyIsIgnored(int nm, int prefix, OPTK *fopt, int count, int c)
{
  if(c == WPE_SUBMENU_NO_KEY)
    return 1;
  if(WpeSubmenuHangsFromBar(nm))
    return 0;
  if(prefix && c == prefix)
    return 1;                   /* the prefix that opened this dropdown, again */
  return WpeSubmenuKeyIsRowAltForm(fopt, count, c);
}

/* The menu loop owns selection and keys; the box owner owns place and pictures. */
typedef struct
{
  int nm;
  int prefix;
  int count;
  int view;                     /* rows the box shows; fewer than count on a low screen */
  int top;                      /* the first of them */
  int n;
  int nold;
  int resize_may_close;
  OPTK *fopt;
  FENSTER *f;
  WpeBox box;
} WpeSubmenuBox;

/**
 * WpeSubmenuPaintRow - Paint one dropdown row in its ordinary or chosen colours.
 * @menu: the dropdown's rows and current placement; @n: the row;
 * @selected: nonzero for the row the user can accept with Return.
 *
 * The same row painter serves the owner's full draw and the loop's small
 * selection updates, so moving to another row never changes the menu's frame.
 */
static void WpeSubmenuPaintRow(WpeSubmenuBox *menu, int n, int selected)
{
  WpeBox *box = &menu->box;
  int x = box->at.bx_left;
  int y = box->at.bx_top + n - menu->top + 1;
  int right = box->at.bx_right;
  FENSTER *f = menu->f;
  OPTK *row = &menu->fopt[n];

  if(n < menu->top || n >= menu->top + menu->view)
    return;
  if(selected)
    e_pr_str_scan(x + 3, y, row->t, f->fb->mz.fb, row->x, 1,
                  f->fb->mz.fb, x + 2, right - 2);
  else
    e_pr_str_scan(x + 3, y, row->t, f->fb->mt.fb, row->x, 1,
                  f->fb->ms.fb, x + 2, right - 2);
}

/**
 * WpeSubmenuPaintRows - Paint the rows in view, and say where more are.
 * @menu: the dropdown; its row @menu->n is the chosen one.
 *
 * What the user gets: on a screen too low for the whole menu the rows scroll
 * with the highlight, and a ^ or a v in the frame says that there are more.
 */
static void WpeSubmenuPaintRows(WpeSubmenuBox *menu)
{
  WpeBox *box = &menu->box;
  int colour = menu->f->fb->mr.fb, i;
  int side = box->at.bx_right - 1;      /* the frame's own column; the shadow is behind it */

  for(i = menu->top; i < menu->top + menu->view; i++)
    WpeSubmenuPaintRow(menu, i, i == menu->n);
  if(menu->view >= menu->count)
    return;
  e_pr_char(side, box->at.bx_top + 1,
            menu->top > 0 ? '^' : RE6, colour);
  e_pr_char(side, box->at.bx_bottom - 1,
            menu->top + menu->view < menu->count ? 'v' : RE6, colour);
}

/**
 * WpeSubmenuShowRow - Move the highlight from row @nold to row @n.
 * @menu: the dropdown.
 *
 * A row out of view comes into view: the rows scroll by as little as it takes.
 */
static void WpeSubmenuShowRow(WpeSubmenuBox *menu, int n, int nold)
{
  int top = menu->top;

  menu->n = n;
  if(n < top)
    top = n;
  else if(n >= top + menu->view)
    top = n - menu->view + 1;
  if(top != menu->top)
  {
    menu->top = top;
    if(menu->box.fits)
      WpeSubmenuPaintRows(menu);
    return;
  }
  if(nold < menu->count && nold >= 0)
    WpeSubmenuPaintRow(menu, nold, 0);
  WpeSubmenuPaintRow(menu, n, 1);
}

/**
 * WpeSubmenuRowBeyond - The next row out of view, for a step of the wheel or a click on a mark.
 * @menu: the dropdown; @step: +1 for the rows below, -1 for those above; @n: the row highlighted.
 * Return: the row to highlight, which comes into view; @n when there is none on that side.
 */
static int WpeSubmenuRowBeyond(WpeSubmenuBox *menu, int step, int n)
{
  int i = step > 0 ? menu->top + menu->view : menu->top - 1;

  while(i >= 0 && i < menu->count && !WpeSubmenuRowSelectable(menu->fopt, i))
    i += step;                  /* a divider is not a row to rest on */
  return i >= 0 && i < menu->count ? i : n;
}

/**
 * WpeSubmenuDraw - Draw every row at the place the owner just chose.
 * @box: the dropdown's box.
 *
 * On a resize the saved old-screen background is already gone.  A complete
 * dropdown is drawn over the new desk with its current row still selected;
 * if every row no longer fits, it says GONE rather than hiding a command.
 * At its first opening, an undersized screen instead leaves the dropdown
 * undrawn but its hotkeys available, so a command such as Search > Find
 * remains reachable.
 */
static WpeBoxDrawn WpeSubmenuDraw(WpeBox *box)
{
  WpeSubmenuBox *menu = box->self;

  if(!box->fits)
  {
    if(menu->resize_may_close)
      return WPE_BOX_GONE;
    return WPE_BOX_DRAWN;
  }
  if(wpe_box_dropdown_frame(box, menu->f->fb->mt.fb, menu->f->fb->mr.fb) != 0)
    return WPE_BOX_NO_MEMORY;
  WpeSubmenuPaintRows(menu);
  return WPE_BOX_DRAWN;
}

/* Rows of the screen a dropdown's rows cannot have: the menu bar, the status
   row and the two of its own frame (the place rules of we_layout.c). */
#define WPE_SUBMENU_TAKEN_ROWS 4
/* A box that would show fewer rows than this is not drawn; its letters work. */
#define WPE_SUBMENU_VIEW_MIN   3

/**
 * WpeSubmenuRowsThatFit - How many of a dropdown's rows the screen has room for.
 * @count: its rows.
 * Return: @count when they all fit, or when so few would that the box is not
 * drawn at all (WpeSubmenuDraw).
 */
static int WpeSubmenuRowsThatFit(int count)
{
  int rows = MAXSLNS - WPE_SUBMENU_TAKEN_ROWS;

  return rows < count && rows >= WPE_SUBMENU_VIEW_MIN ? rows : count;
}

/**
 * WpeSubmenuBoxInit - Give a dropdown its placement rule and drawing state.
 * @menu: receives the state; the remaining arguments describe the requested
 * corners, bar index (or WPE_SUBMENU_NO_BAR_MENU), prefix, rows and window.
 *
 * A real bar menu hangs from row one and moves left at the right edge.  A
 * prefix menu keeps its supplied corner with HINTED: Alt-A and Alt-Q open
 * upward, and forcing those menus under the bar would hide their context.
 */
static void WpeSubmenuBoxInit(WpeSubmenuBox *menu, int xa, int ya, int xe, int ye,
                              int nm, int prefix, OPTK *fopt, FENSTER *f)
{
  memset(menu, 0, sizeof *menu);
  menu->nm = nm;
  menu->prefix = prefix;
  menu->count = ye - ya - 1;
  menu->view = WpeSubmenuRowsThatFit(menu->count);
  menu->fopt = fopt;
  menu->f = f;
  menu->n = WpeSubmenuFirstRow(fopt, menu->count);
  menu->nold = menu->n;
  menu->box.self = menu;
  menu->box.draw = WpeSubmenuDraw;
  menu->box.place.w = xe - xa + 1;
  menu->box.place.h = menu->view + 2;
  menu->box.place.x_hint = xa;
  if(WpeSubmenuHangsFromBar(nm))
  {
    menu->box.what = "a dropdown";
    menu->box.place.anchor = WPE_BOX_FROM_BAR;
  }
  else
  {
    menu->box.what = "a prefix's dropdown";
    menu->box.place.anchor = WPE_BOX_HINTED;
    menu->box.place.y_hint = ya;
  }
}

/**
 * WpeSubmenuRestore - Put back the current background without leaving the stack.
 * @menu: the open dropdown.
 *
 * A row action or global editor shortcut runs after the dropdown is out of
 * sight, as before.  The owner keeps the hidden dropdown out of its resize
 * walk, so a dialog above it never saves the dropdown in its background.  If
 * that key is not a command, the owner can draw the same box again.
 */
static void WpeSubmenuRestore(WpeSubmenuBox *menu)
{
  if(menu->box.pic != NULL)
  {
    e_close_view(menu->box.pic, 1);
    menu->box.pic = NULL;
  }
  wpe_box_hide(&menu->box);
}

/**
 * WpeSubmenuClose - Restore the desk and leave the owner's stack.
 * @menu: the open, or resize-GONE, dropdown.
 */
static void WpeSubmenuClose(WpeSubmenuBox *menu)
{
  WpeSubmenuRestore(menu);
  wpe_box_close(&menu->box);
}

/**
 * WpeSubmenuRunItem - Run the chosen row after putting the dropdown away.
 * @menu: the open dropdown; @row: the row whose action the user chose.
 *
 * The dropdown remains on the owner stack while the action runs, matching the
 * screen-owner lifetime the menu had before.  A dialog opened by the action is
 * therefore above it, and closing the dropdown afterwards cannot restore over
 * that dialog.
 */
static void WpeSubmenuRunItem(WpeSubmenuBox *menu, OPTK *row)
{
  WpeSubmenuRestore(menu);
  row->fkt(menu->f);
  wpe_box_close(&menu->box);
}

/* What the dropdown returns when it closed without a choice (Esc). */
#define WPE_SUBMENU_CLOSED 255

#if MOUSE
/* How the button held on a title ended, as WpeSubmenuFollow tells it. */
#define WPE_FOLLOW_STAY   0     /* the dropdown stays open for the keys */
#define WPE_FOLLOW_ACCEPT 1     /* released on a row: run it */
#define WPE_FOLLOW_CLOSE  2     /* released off the menu: close it */
#define WPE_FOLLOW_SWITCH 3     /* the pointer went over another title */

/* The dropdown's box and rows as a held button follows the pointer over them. */
typedef struct
{
  WpeSubmenuBox *menu;
  int xa, ya, xe, ye;           /* the box */
  int nm;                       /* the bar title the dropdown hangs from */
  int count;                    /* rows, dividers included */
  OPTK *fopt;
  int n, nold;                  /* the row highlighted, the row drawn */
  int to;                       /* the title the pointer went over */
  int reopened;                 /* the hold began on the open dropdown's own title */
  int pressed;                  /* the hold began on a press inside the open
                                   dropdown's rows */
} WpeSubmenuTrack;

/**
 * WpeSubmenuTrackRow - Highlight the row the held pointer is over.
 * @t: the tracking state; the pointer is in e_mouse.
 *
 * What the user sees: the row under the button follows the pointer, a
 * divider keeps the highlight where it was.
 */
static void WpeSubmenuTrackRow(WpeSubmenuTrack *t)
{
  extern struct mouse e_mouse;
  int i = e_mouse.y - t->ya - 1 + t->menu->top;

  if(WpeSubmenuRowSelectable(t->fopt, i))
    t->n = i;
  if(t->nold == t->n)
    return;
  WpeSubmenuShowRow(t->menu, t->n, t->nold);
  t->nold = t->n;
  e_refresh();
}

/**
 * WpeSubmenuTitleUnderPointer - Which bar title the pointer is over.
 * Return: the title's index in the bar (the menu it opens).
 */
static int WpeSubmenuTitleUnderPointer(void)
{
  extern struct mouse e_mouse;
  extern int e_mn_men;
  extern OPT opt[];
  int i;

  for(i = 1; i < MENOPT; i++)
    if(e_mouse.x < opt[i].x - e_mn_men)
      break;
  return i - 1;
}

/**
 * WpeSubmenuTrackStep - One step of the held button: the row or the title
 * the pointer is over.
 * @t: the tracking state.
 * Return: 1 when the pointer went over another title (t->to is its menu),
 * 0 to keep following.
 */
static int WpeSubmenuTrackStep(WpeSubmenuTrack *t)
{
  extern struct mouse e_mouse;

  if(e_mouse.y > t->ya && e_mouse.y < t->ye)
    WpeSubmenuTrackRow(t);
  else if(e_mouse.y == 0)
  {
    t->to = WpeSubmenuTitleUnderPointer();
    if(t->to != t->nm)
      return(1);
  }
  return(0);
}

/**
 * WpeSubmenuReleasePlace - What a release where the pointer is asks for.
 * @t: the tracking state; the pointer is in e_mouse.
 *
 * What the user gets: letting go on a row runs it, letting go on the title
 * the dropdown hangs from leaves it open for the keyboard (a click on a
 * title) or, when the press was on that title of an open dropdown, closes
 * it (Turbo Vision), letting go on another title opens that title's
 * dropdown (with no motion in between), letting go on a divider leaves the
 * dropdown open, and letting go anywhere else closes the menu.  @t->to is
 * set when another title is asked for.
 */
static int WpeSubmenuReleasePlace(WpeSubmenuTrack *t)
{
  extern struct mouse e_mouse;

  if(e_mouse.y > t->ya && e_mouse.y < t->ye &&
     e_mouse.x > t->xa && e_mouse.x < t->xe)
  {
    /* no bar menu has a divider today; a dropdown that gains one keeps it open */
    if(WpeSubmenuRowSelectable(t->fopt, e_mouse.y - t->ya - 1 + t->menu->top))
    {
      /* a tap lets go in the read that pressed: no step of the hold named
         the row, so the row let go on is the one that runs, not the one
         highlighted when the dropdown opened */
      WpeSubmenuTrackRow(t);
      return(WPE_FOLLOW_ACCEPT);
    }
    return(WPE_FOLLOW_STAY);
  }
  if(e_mouse.y == 0)
  {
    t->to = WpeSubmenuTitleUnderPointer();
    if(t->to != t->nm)
      return(WPE_FOLLOW_SWITCH);
    if(t->reopened)
      return(WPE_FOLLOW_CLOSE);
    return(WPE_FOLLOW_STAY);
  }
  return(WPE_FOLLOW_CLOSE);
}

/**
 * WpeSubmenuFollow - Follow the held button over the open dropdown.
 * @t: the tracking state.
 *
 * What the user gets: a menu opened by the press is followed by the pointer
 * while the button is down, across the rows and across the other titles of
 * the bar (their dropdown opens in turn), the Turbo Vision way.  The editor
 * sleeps in its own loop meanwhile (the held-button owner), so a request to
 * end it is served with the button down.  A hold that a new size, another
 * window on top or a lost display ended chose nothing.
 * Return: one of the WPE_FOLLOW_ codes.
 */
static int WpeSubmenuFollow(WpeSubmenuTrack *t)
{
  EHold hold;
  int outcome = WPE_FOLLOW_STAY;
  int pressed = t->reopened || t->pressed;
                            /* the button was down when the menu opened;
                               a press on the own title or on a row is one
                               by itself */

  e_hold_begin(&hold, "a menu opened by a press");
  while(e_hold_next(&hold, E_HOLD_ON_EVENT))
  {
    pressed = 1;
    if(WpeSubmenuTrackStep(t))
    {
      outcome = WPE_FOLLOW_SWITCH;
      break;
    }
  }
  if(pressed && outcome == WPE_FOLLOW_STAY && e_hold_ended_by_release(&hold))
    outcome = WpeSubmenuReleasePlace(t);
  e_hold_end(&hold);
  return(outcome);
}

/**
 * WpeSubmenuTrackInit - Start tracking a held button over a dropdown.
 * @t: the state to fill; the other arguments are the dropdown's.
 */
static void WpeSubmenuTrackInit(WpeSubmenuTrack *t, WpeSubmenuBox *menu,
                                int xa, int ya, int xe, int ye, int nm,
                                int count, OPTK *fopt, int n, int nold)
{
  t->menu = menu;
  t->xa = xa;
  t->ya = ya;
  t->xe = xe;
  t->ye = ye;
  t->nm = nm;
  t->count = count;
  t->fopt = fopt;
  t->n = n;
  t->nold = nold;
  t->to = nm;
  t->reopened = 0;
  t->pressed = 0;
}

/* What WpeSubmenuLeaveAfterFollow returns when the dropdown stays. */
#define WPE_SUBMENU_STAYS (-1)

/**
 * WpeSubmenuLeaveAfterFollow - Put the dropdown away when the held button
 * asked for another menu or for none.
 * @menu: the open dropdown; @t: the tracking state; @outcome: what the
 * follow returned.
 *
 * What the user gets: a pointer that went over another title opens that
 * title's menu, and a release off the menu, or on the title of a dropdown
 * that was open, closes it and runs nothing.
 * Return: what the dropdown returns (the title to open next, or
 * WPE_SUBMENU_CLOSED), or WPE_SUBMENU_STAYS when it stays open.
 */
static int WpeSubmenuLeaveAfterFollow(WpeSubmenuBox *menu,
                                      const WpeSubmenuTrack *t, int outcome)
{
  if(outcome == WPE_FOLLOW_SWITCH)
  {
    /* the pointer went over another title: restore what was behind */
    WpeSubmenuClose(menu);
    return(t->to);
  }
  if(outcome == WPE_FOLLOW_CLOSE)
  {
    /* let go off the menu: it closes and nothing runs */
    WpeSubmenuClose(menu);
    return(WPE_SUBMENU_CLOSED);
  }
  return(WPE_SUBMENU_STAYS);
}

/**
 * WpeSubmenuKeyAfterFollow - The key the dropdown's loop starts from.
 * @outcome: a WPE_FOLLOW_ code that did not switch menus.
 * Return: the accept key for a release on a row, 0 (no key) to wait for the
 * keyboard.
 */
static int WpeSubmenuKeyAfterFollow(int outcome)
{
  if(outcome == WPE_FOLLOW_ACCEPT)
    return(MBKEY);
  return(0);
}
#endif

#if MOUSE
/**
 * WpeSubmenuSettleFollow - Put what a followed press asked for into effect.
 * @t: the tracking state; @menu: the open dropdown; @outcome: what the
 * follow returned.
 * @n: @nold: the row highlighted and drawn; updated when the dropdown stays.
 * @c: receives the key the dropdown goes on with when it stays.
 * Return: WPE_SUBMENU_STAYS when the dropdown stays open, else what the
 * dropdown returns to its caller.
 */
static int WpeSubmenuSettleFollow(WpeSubmenuTrack *t, WpeSubmenuBox *menu,
                                  int outcome, int *n, int *nold, int *c)
{
  int left = WpeSubmenuLeaveAfterFollow(menu, t, outcome);

  if(left != WPE_SUBMENU_STAYS)
    return(left);
  *n = t->n;
  *nold = t->nold;
  *c = WpeSubmenuKeyAfterFollow(outcome);
  return(WPE_SUBMENU_STAYS);
}

/**
 * WpeSubmenuIsOwnTitle - Is this the click on the open dropdown's own title?
 * @c: what the mouse handler returned for the click.
 * @nm: the bar title the dropdown hangs from.
 * Return: non-zero for a click on the title the dropdown hangs from.
 */
static int WpeSubmenuIsOwnTitle(int c, int nm)
{
  extern OPT opt[];

  return(WpeSubmenuHangsFromBar(nm) && c == opt[nm].as);
}

/**
 * WpeSubmenuFollowOwnTitle - Follow a press on the open dropdown's own title.
 * @t: the tracking state of the open dropdown (its box, title and rows were
 * set when the dropdown opened); the row highlighted and drawn are taken
 * from @n and @nold.
 *
 * What the user gets, as in Turbo Vision: clicking File while the File
 * dropdown is open closes it, and so does a drag that comes back to the
 * title and lets go there, while a drag to a row runs that row and a drag to
 * another title opens that title's menu.
 * Return: one of the WPE_FOLLOW_ codes.
 */
static int WpeSubmenuFollowOwnTitle(WpeSubmenuTrack *t, int n, int nold)
{
  t->n = n;
  t->nold = nold;
  t->to = t->nm;
  t->reopened = 1;
  return(WpeSubmenuFollow(t));
}

/**
 * WpeSubmenuOwnTitleClicked - Handle the press on the open dropdown's own
 * title: follow it, then close, switch or stay.
 * @t: the tracking state; @menu: the open dropdown.
 * @n: @nold: the row highlighted and drawn; updated when the dropdown stays.
 * @c: receives the key the dropdown goes on with when it stays.
 *
 * What the user gets: the click on the title closes the dropdown, a drag to
 * a row runs it, and a hold a key ended leaves the dropdown open for the
 * keys.
 * Return: WPE_SUBMENU_STAYS when the dropdown stays open, else what the
 * dropdown returns to its caller.
 */
static int WpeSubmenuOwnTitleClicked(WpeSubmenuTrack *t, WpeSubmenuBox *menu,
                                     int *n, int *nold, int *c)
{
  int outcome = WpeSubmenuFollowOwnTitle(t, *n, *nold);

  return(WpeSubmenuSettleFollow(t, menu, outcome, n, nold, c));
}

/**
 * WpeSubmenuPressIsOnRows - Is the press the pointer just made inside the
 * rows of the open dropdown?
 * @xa, @ya, @xe, @ye: the dropdown's box now.
 * Return: non-zero for a press inside the box, off its frame.
 */
static int WpeSubmenuPressIsOnRows(int xa, int ya, int xe, int ye)
{
  extern struct mouse e_mouse;

  return(e_mouse.y > ya && e_mouse.y < ye && e_mouse.x > xa && e_mouse.x < xe);
}

/**
 * WpeSubmenuMarkPressed - Is the press on the ^ or the v that says there are more rows?
 * @menu: the dropdown.
 * Return: -1 for the ^, +1 for the v, else 0.
 */
static int WpeSubmenuMarkPressed(const WpeSubmenuBox *menu)
{
  extern struct mouse e_mouse;
  const WpeBoxRect *at = &menu->box.at;

  if(menu->view >= menu->count || e_mouse.x != at->bx_right - 1)
    return(0);
  if(e_mouse.y == at->bx_top + 1 && menu->top > 0)
    return(-1);
  return(e_mouse.y == at->bx_bottom - 1 && menu->top + menu->view < menu->count);
}

/**
 * WpeSubmenuScrolls - Does this scroll a dropdown that is taller than the screen?
 * @menu: the dropdown; @c: what was read, 0 when it is used up; @n: the row highlighted, updated.
 * Return: 1 for a step of the wheel and for a press on one of the two marks.
 */
static int WpeSubmenuScrolls(WpeSubmenuBox *menu, int *c, int *n)
{
  int step = *c == WPE_SCROLL_UP ? -1 : *c == WPE_SCROLL_DOWN;

  if(menu->view >= menu->count)
    return(0);
  if(*c == -1 && (step = WpeSubmenuMarkPressed(menu)) != 0)
    (void)e_hold_until_release("a click on a menu's mark");
  if(step == 0)
    return(0);
  *n = WpeSubmenuRowBeyond(menu, step, *n);
  *c = 0;
  return(1);
}

/**
 * WpeSubmenuRowPressed - Handle a press inside the rows of the open dropdown:
 * follow it, then run, close, switch or stay.
 * @t: the tracking state; @menu: the open dropdown; @xa, @ya, @xe, @ye: its
 * box now (a resize may have moved it).
 * @n: @nold: the row highlighted and drawn; updated when the dropdown stays.
 * @c: receives the key the dropdown goes on with when it stays.
 *
 * What the user gets, as for a menu opened by the press: the row runs where
 * the button is let go, not where it was pressed.  A drag from a row onto a
 * divider and a release there runs nothing and leaves the dropdown open,
 * a release on another row runs that row and a release off the menu closes
 * it.
 * Return: WPE_SUBMENU_STAYS when the dropdown stays open, else what the
 * dropdown returns to its caller.
 */
static int WpeSubmenuRowPressed(WpeSubmenuTrack *t, WpeSubmenuBox *menu,
                                int xa, int ya, int xe, int ye,
                                int *n, int *nold, int *c)
{
  int outcome;

  t->xa = xa;
  t->ya = ya;
  t->xe = xe;
  t->ye = ye;
  t->n = *n;
  t->nold = *nold;
  t->to = t->nm;
  t->reopened = 0;
  t->pressed = 1;
  outcome = WpeSubmenuFollow(t);
  return(WpeSubmenuSettleFollow(t, menu, outcome, n, nold, c));
}

#endif

/** WpeSubmenuCorners - Where the owner put the box: its four corners. */
static void WpeSubmenuCorners(const WpeSubmenuBox *menu, int *xa, int *ya, int *xe, int *ye)
{
  *xa = menu->box.at.bx_left;
  *ya = menu->box.at.bx_top;
  *xe = menu->box.at.bx_right;
  *ye = menu->box.at.bx_bottom;
}

/* sub menu box; @prefix is the key that opened a dropdown hanging from no
   bar menu (0 for the bar menus) */
static int WpeHandleSubmenu_run(int xa, int ya, int xe, int ye, int nm, int prefix,
                                OPTK * fopt, FENSTER * f)
{
#if MOUSE
  WpeSubmenuTrack track;
  int             outcome, left;
#endif
  WpeSubmenuBox   menu;
  WpeBoxDrawn     drawn;
  int             count = ye - ya - 1;      /* rows in the box, dividers included */
  int             i, n, nold, c = 0;
  extern OPT      opt[];

  WpeSubmenuBoxInit(&menu, xa, ya, xe, ye, nm, prefix, fopt, f);
  n = menu.n;
  nold = n;
  drawn = wpe_box_open(&menu.box);
  if(drawn == WPE_BOX_NO_MEMORY)
  {
    e_error(e_msg[ERR_LOWMEM], 0, f->fb);
    return(WPE_ESC);
  }
  if(drawn != WPE_BOX_DRAWN)
    return(WPE_SUBMENU_CLOSED);
  menu.resize_may_close = 1;
  if(menu.view < count)         /* fewer rows than asked for: the box is where the owner put it */
    WpeSubmenuCorners(&menu, &xa, &ya, &xe, &ye);

#if MOUSE
  /* show the actual changes */
  e_refresh();
  /* while the button that opened the dropdown is down: follow the pointer */
  WpeSubmenuTrackInit(&track, &menu, xa, ya, xe, ye, nm, count, fopt, n, nold);
  outcome = WpeSubmenuFollow(&track);
  left = WpeSubmenuLeaveAfterFollow(&menu, &track, outcome);
  if(left != WPE_SUBMENU_STAYS)
    return(left);
  n = track.n;
  nold = track.nold;
  c = WpeSubmenuKeyAfterFollow(outcome);
#endif

  while(c != WPE_ESC)
  {
    if(nold != n)
    {
      WpeSubmenuShowRow(&menu, n, nold);
      /* save the selection */
      nold = n;
    }
    menu.n = n;
#if MOUSE
    if(c != MBKEY)
    {
      c = e_toupper(WpeMenuGetch());
      if(WpeSubmenuScrolls(&menu, &c, &n))
        continue;                      /* the menu scrolled and stays */
      if(c == -1)
      {
        if(WpeSubmenuPressIsOnRows(xa, ya, xe, ye))
        {
          left = WpeSubmenuRowPressed(&track, &menu, xa, ya, xe, ye,
                                      &n, &nold, &c);
          if(left != WPE_SUBMENU_STAYS)
            return(left);
          continue;                    /* a row let go on runs, else the keys */
        }
        c = e_m2_mouse(xa, ya, xe, ye, fopt + menu.top);
        if(WpeSubmenuIsOwnTitle(c, nm))
        {
          left = WpeSubmenuOwnTitleClicked(&track, &menu, &n, &nold, &c);
          if(left != WPE_SUBMENU_STAYS)
            return(left);
          continue;                    /* a row let go on runs, else the keys */
        }
      }
    }
    else
      c = WPE_CR;  /* mouse released at a proper place, submenu item accepted */
#else
    c = e_toupper(WpeMenuGetch());
#endif

    if(c == WPE_RESIZE)
    {
      if(menu.box.open == WPE_BOX_GONE_OPEN)
      {
        WpeSubmenuClose(&menu);
        return(WPE_SUBMENU_CLOSED);
      }
      WpeSubmenuCorners(&menu, &xa, &ya, &xe, &ye);
      nold = n;
      continue;
    }

    /* check main menu shortcut keys */
    for(i = 0; i < MENOPT; i++)
      if(c == opt[i].as)
      {
        WpeSubmenuClose(&menu);
        return(i);
      }

    /* check submenu items' shortcut keys.  Match the plain hotkey letter
       (e.g. 'g' for "Go to Line") and, in a bar menu, its Alt-<letter> form,
       so the shortcut the item advertises (e.g. "Go to Line  Alt G") works
       with the menu open, not only the bare letter.  A dropdown with no bar
       menu advertises a prefix and a letter instead, so there the Alt form
       is no shortcut (WpeSubmenuRowAltShortcut returns 0 for it). */
    for(i = 0; i < count; i++)
    {
      int hk = fopt[i].o;
      int alt = WpeSubmenuRowAltShortcut(nm, hk);
      if(!WpeSubmenuRowSelectable(fopt, i))
        continue;
      if(c == hk || (alt && c == alt))
      {
        WpeSubmenuRunItem(&menu, &fopt[i]);
        return(WPE_ESC);
      }
    }

    if(c == Alt0)
      c = WPE_ESC;

    if(c == WPE_CR)     /* submenu item accepted */
    {
      if(!WpeSubmenuRowSelectable(fopt, n))
        continue;                       /* a divider runs nothing */
      WpeSubmenuRunItem(&menu, &fopt[n]);
      return(WPE_ESC);
    }
    else if(c == CUP || c == CtrlP)     /* going up in the submenu */
      n = WpeSubmenuStepRow(fopt, count, n, -1);
    else if(c == CDO || c == CtrlN)     /* going down in the submenu */
      n = WpeSubmenuStepRow(fopt, count, n, 1);
    else if(c == CLE || c == CtrlB)     /* going left in the main menu */
    {
      if(!WpeSubmenuHangsFromBar(nm))
        continue;                       /* no neighbouring menu: stay */
      c = nm > 0 ? nm - 1 : MENOPT - 1;
      break;
    }
    else if(c == CRI || c == CtrlF)     /* going right in the main menu */
    {
      if(!WpeSubmenuHangsFromBar(nm))
        continue;                       /* no neighbouring menu: stay */
      c = nm < MENOPT - 1 ? nm + 1 : 0;
      break;
    }
    else if(c == POS1 || c == CtrlA)    /* to the top in the submenu */
      n = WpeSubmenuFirstRow(fopt, count);
    else if(c == ENDE || c == CtrlE)    /* to the bottom in the submenu */
      n = WpeSubmenuLastRow(fopt, count);
    else if(WpeSubmenuKeyIsIgnored(nm, prefix, fopt, count, c))
      continue;                         /* the dropdown stays as it is */
    else
    {
      /* this is the anything else case, ESC, keys which are not listed in
         the submenu */
      WpeSubmenuRestore(&menu);
      /* Fall back to the SAME global-shortcut dispatch the editor uses, so a
         Run/Compile/Debug shortcut (Alt-U Run, Alt-M Make, Ctrl-F9, ...) works
         with the menu open too -- e_tst_dfkt alone does not know the prog
         shortcuts (those live in e_prog_switch).  Mirrors we_edit.c. */
      if(c != WPE_ESC && e_menu_key_to_editor(f, c) == 0)
      {
        wpe_box_close(&menu.box);
        return(WPE_ESC);
      }
      /* the key was not the editor's either: the dropdown comes back */
      menu.n = n;
      drawn = wpe_box_redraw(&menu.box);
      if(drawn != WPE_BOX_DRAWN)
      {
        WpeSubmenuClose(&menu);
        return(WPE_SUBMENU_CLOSED);
      }
    }
  }
  WpeSubmenuClose(&menu);
  return(c == WPE_ESC ? WPE_SUBMENU_CLOSED : c);
}

/* WpeHandleSubmenu - public entry to the dropdown engine (top File/Edit menus and
   the Alt-Q language-server menu).  wpe_box_open enters the screen owner and
   keeps the dropdown on its stack for its whole lifetime, so output, a stop or
   a server update waits for it to close instead of drawing under the box. */
int WpeHandleSubmenu(int xa, int ya, int xe, int ye, int nm, OPTK * fopt, FENSTER * f)
{
  int ret;
  wpe_test_menu_enter(nm, fopt, ye - ya - 1);
  ret = WpeHandleSubmenu_run(xa, ya, xe, ye, nm, 0, fopt, f);
  wpe_test_menu_leave();
  return(ret);
}

/**
 * WpeHandleSubmenuFromPrefix - Run a dropdown opened by a key prefix.
 * @xa, @ya, @xe, @ye: the box; @prefix: the key that opened it (AltA, AltQ);
 * @fopt: the rows; @f: the current window.
 * Return: a menu-bar index when the user pressed that menu's Alt letter
 * (the caller then opens that menu), anything else when a row ran or the
 * box was dismissed.
 *
 * Used by the assistant's Alt-A menu and the language server's Alt-Q menu.
 * Their rows advertise "<prefix> <letter>", so pressing the prefix again,
 * or the Alt form of a row letter, leaves the dropdown as it is, and Left
 * and Right have no neighbouring menu to move to.
 */
int WpeHandleSubmenuFromPrefix(int xa, int ya, int xe, int ye, int prefix,
                               OPTK * fopt, FENSTER * f)
{
  int ret;
  wpe_test_menu_enter(WPE_SUBMENU_NO_BAR_MENU, fopt, ye - ya - 1);
  ret = WpeHandleSubmenu_run(xa, ya, xe, ye, WPE_SUBMENU_NO_BAR_MENU, prefix, fopt, f);
  wpe_test_menu_leave();
  return(ret);
}

/*      fill "options" struct */
OPTK WpeFillSubmenuItem(char *t, int x, char o, int(*fkt) ())
{
  OPTK            opt;

  opt.t = t;
  opt.x = x;
  opt.o = o;
  opt.fkt = fkt;
  return(opt);
}

