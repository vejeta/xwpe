/* we_fl_unix.c                                           */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "we_listorder.h"
#include "we_ai.h"
#include "we_buffer.h"
#include "we_cancel.h"
#include "we_rowkey.h"
#include "we_fmt.h"
#include "we_fit.h"
#include "we_lineend.h"
#include "we_rowfind.h"
#include "we_child.h"
#include "we_startcmd.h"
#include "we_rundir.h"
#include "we_startplan.h"
#include "we_fileop.h"
#include "we_endwork.h"
#include "we_manpat.h"
#include "we_layout.h"
#include "we_far.h"
#include "we_places.h"

#ifdef UNIX

#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>

struct dirfile *e_make_win_list(FENSTER * f);

#ifdef NOSYMLINKS
#define lstat(x,y)  stat(x,y)
#undef S_ISLNK
#define S_ISLNK(x)  0
#else
#include <unistd.h>
#endif

/** The three transfers; the numbers are the folder walk's `sw`. */
/* The name Make Directory gives the folder it creates. */
#define E_NEW_DIR_NAME "new.dir"
#define FM_TRANSFER_MOVE 0
#define FM_TRANSFER_COPY 1
#define FM_TRANSFER_LINK 2

/* What the bottom row calls the reading of a folder for the File Manager's
   list while it runs, the label the list carries, and the label when the user
   stopped the reading and the list holds the names read so far. */
#define FM_LIST_WHAT      "Folder"
#define FM_FILES_LABEL    "Files:"
#define FM_FILES_STOPPED  "Files (stopped):"
#define FM_LIST_STOPPED   "Stopped: the list holds only the names read so far."
#define FM_TREE_WHAT      "Folders"
#define FM_TREE_LABEL     "DirTree:"
#define FM_TREE_STOPPED_LABEL "DirTree (stopped):"
#define FM_TREE_STOPPED   "Stopped: the folders list only the names read so far."
#define FM_ASK_WHAT       "Asking the folder"
#define FM_MKDIR_WHAT     "MKdir"
#define FM_ATTR_WHAT      "Attributes"
#define FM_ENTER_WHAT     "ChDir"
#define FM_LOOK_STOPPED   "Stopped: nothing was changed."
#define FM_ENTER_STOPPED  "Stopped: the folder is the one it was."

/* The file operations below, in the order they are used (the owner of names
   is we_fileop.c; this file is its File Manager side). */
static WpeFileOpKind fm_kind_of_transfer(int sw);
/** What the caller of an operation knows of its source; one it has not looked at is looked at in the work. */
typedef enum { FM_SOURCE_UNSEEN, FM_SOURCE_FILE, FM_SOURCE_FOLDER } FmSourceIs;
static int fm_run_as(FENSTER *f, WpeFileOpKind kind, const char *src, const char *dst, int opt, FmSourceIs as);
static void fm_say(FENSTER *f, const WpeFileOpOutcome *o);
static void fm_say_dropped(FENSTER *f, const WpeFileOpOutcome *o, int dropped);
static int fm_look_first(FENSTER *f, const char *what, const char *path, int follow, struct stat *buf);
static int fm_look_ends(FENSTER *f, WpeWork *work);
static const char *fm_work_words(WpeFileOpKind kind);
static int fm_remove_dir(char *dirct, FENSTER * f, int opt);
static char *WpeWastebasketDir(ECNT *cn);

int e_select_project(ECNT *cn, char *path);   /* we_prog.c */
int e_create_project(ECNT *cn, char *path);   /* we_prog.c */
int e_wrt_prj_fl(FENSTER *f);                  /* we_prog.c */

#ifdef DEBUG
int SpecialError(char *text, int sw, FARBE *f, char *file, int line)
{
  fprintf(stderr, "\nFile \"%s\" line %d\n", file, line);
  return e_error(text, sw, f);
}

#define e_error(text, sw, f) SpecialError(text, sw, f, __FILE__, __LINE__)
#endif


/* setup the file-manager structures 
   'dirct' or the current dir. is used to 
   search for directories and files */
/* sw | file manager type
   ------------------------
   0  | open/new file
   1  | read block of text from file
   2  | write block of text to file
   3  | execute file
   4  | save as
   5  | add file to project
   6  | wastebasket

*/

#define FM_SHARE_NUM   3     /* the window takes this share of the screen ... */
#define FM_SHARE_DEN   4
#define FM_MIN_W      55     /* never smaller than the old box   */
#define FM_MAX_W      77     /* ...nor stretched edge to edge     */
#define FM_MIN_H      20
#define FM_MAX_H      29     /* cap height -> ~20 rows of listing */
#define FM_FIRST       1     /* first column and row it may start on */
#define FM_BELOW       1     /* the status row under its last row */
#define FM_LIST_TOP    6     /* the lists' first row, below the window's top */
#define FM_SHORT_LIST_BELOW 1 /* a short window's list ends this far above its lower edge */
#define FM_LEAST_LIST_ROWS  2 /* the scroll bar's two arrows */
#define FM_LEAST_H     (FM_LIST_TOP + FM_LEAST_LIST_ROWS + FM_SHORT_LIST_BELOW)  /* lower: close rows */
#define FM_LABELLED_H  5     /* the least low window with a row for the lists' labels */
#define FM_TINY_H      3     /* a field and one row of names, the list's bar on the frame */
#define FM_TITLE_ROW   2     /* the rows below the top of the window: "Name:" ... */
#define FM_FIELD_ROW   3     /* ... and its field */

/** fm_is_low - Has the window too few rows for the title, field, label and list apart? */
static int fm_is_low(const FENSTER *f)
{
  return(f->e.y - f->a.y < FM_LEAST_H);
}

/** fm_label_row - The row of "Files:" and "DirTree:", or of the word for the other list. */
static int fm_label_row(const FENSTER *f);

#define FM_TREE_NAME_CELLS 14   /* the cells a name of the tree has at least when the window opens on it */

/** fm_tree_drawing_cells - How many cells of lines stand before the name in row @row of the tree. */
static int fm_tree_drawing_cells(const FLWND *tree, int row)
{
  const char *text = tree->df->name[row];
  int cells = 0;

  while(text[cells] != '\0' && (text[cells] <= ' ' || text[cells] >= 127))
    cells++;
  return(cells);
}

/**
 * fm_tree_to_current - Put the tree's bar on the folder the window shows.
 * @b: the file manager, its tree read and its lists placed.
 *
 * What the user gets: the tree shows the folder he is in and the folders in it
 * however deep it lies.  A tree that fits starts at Root as before; one that
 * is longer is rolled until his folder stands in its middle, or lower when
 * nothing more is below, and to the left until the names there have room.
 * Return: the row of the folder in the tree.
 */
static int fm_tree_to_current(FLBFFR *b)
{
  FLWND *tree = b->dw;
  int rows = tree->ye - tree->ya;
  int last_top = tree->df->anz - rows;

  tree->nf = b->cd->anz - 1;
  tree->ja = fm_tree_drawing_cells(tree, tree->nf) + FM_TREE_NAME_CELLS - (tree->xe - tree->xa);
  if(tree->ja < 0)
    tree->ja = 0;
  tree->ia = tree->nf - rows / 2;
  if(tree->ia > last_top)
    tree->ia = last_top;
  if(tree->ia < 0)
    tree->ia = 0;
  return(tree->nf);
}

/** fm_has_labels - Is there a row for "Files:" and "DirTree:"? */
static int fm_has_labels(const FENSTER *f)
{
  return(f->e.y - f->a.y >= FM_LABELLED_H);
}

/**
 * e_fm_field_row - The screen row of the Name and Directory fields.
 *
 * What the user gets: in a low window the field stands under the frame, or under the label, and a click
 * finds it where it is drawn.
 */
int e_fm_field_row(const FENSTER *f)
{
  if(!fm_is_low(f))
    return(f->a.y + FM_FIELD_ROW);
  return(f->a.y + (fm_has_labels(f) ? 2 : 1));
}

/** fm_list_top - The lists' first screen row. */
static int fm_list_top(const FENSTER *f)
{
  return(fm_is_low(f) ? e_fm_field_row(f) + 1 : f->a.y + FM_LIST_TOP);
}

/**
 * e_fm_centered_geometry - The File Manager window's size and place for the
 * screen as it is now.
 * @f: the File Manager window.
 *
 * It grows to about three-quarters of the screen, clamped to a sane minimum
 * (the classic ~56x21) and maximum, then centres it.  So on a big terminal
 * the dir-tree and file-list boxes get many more rows and a bit more width,
 * instead of a fixed small box pinned near the top-left; on an 80x24 terminal
 * it stays about its historical size.  Every inner widget already derives
 * from f->a/f->e (NUM_COLS/LINES_ON_SCREEN are window-relative), so this is
 * the one place the size needs choosing -- the rest scales for free.  The
 * window is placed by it when it opens and again after every resize, so the
 * user finds it, and a box over it, at the same place whether the terminal
 * had that size from the start or was made that size.  On a screen smaller
 * than the least size the window is cut to the room between the bar and the
 * status row, so its last line of keys and its lower edge stay on the
 * screen, and a window too low for its usual rows stands its field and lists
 * close together inside it (fm_is_low), so nothing goes past the status row.
 */
void e_fm_centered_geometry(FENSTER *f)
{
  int w = MAXSCOL * FM_SHARE_NUM / FM_SHARE_DEN;   /* width  as an (e.x - a.x) offset */
  int h = MAXSLNS * FM_SHARE_NUM / FM_SHARE_DEN;   /* height as an (e.y - a.y) offset */
  int room_w = MAXSCOL - 1 - FM_FIRST;
  int room_h = MAXSLNS - 1 - FM_BELOW - FM_FIRST;
  int ax, ay;

  if(w < FM_MIN_W)       w = FM_MIN_W;
  else if(w > FM_MAX_W)  w = FM_MAX_W;
  if(h < FM_MIN_H)       h = FM_MIN_H;
  else if(h > FM_MAX_H)  h = FM_MAX_H;
  if(w > room_w)  w = room_w;
  if(h > room_h)  h = room_h;
  if(h < FM_TINY_H)  h = FM_TINY_H;

  ax = (MAXSCOL - w) / 2;  if(ax < FM_FIRST) ax = FM_FIRST;
  ay = (MAXSLNS - h) / 2;  if(ay < FM_FIRST) ay = FM_FIRST;
  f->a = e_set_pnt(ax, ay);
  f->e = e_set_pnt(ax + w, ay + h);
}

/*
 * Where a list window (Function-Index, Grep, Find, Project, Windows) opens and
 * how big it is, in columns and rows of its corners' distance.
 */
#define LIST_X       22
#define LIST_Y        3
#define LIST_W       35
#define LIST_H       18
#define LIST_SHORT_H  6     /* a lower window starts its list under the frame, with no label above it */
#define LIST_HEAD_ROWS 3    /* else the list starts this far down, under the blank row and the label */

/** e_list_first_row - The screen row a list window's first entry stands on. */
static int e_list_first_row(const FENSTER *f)
{
  if(f->e.y - f->a.y < LIST_SHORT_H)
    return(f->a.y + 1);
  return(f->a.y + LIST_HEAD_ROWS);
}

/** e_list_label - The word above a list, where the window has a row for one. */
static void e_list_label(FENSTER *f, int x, WpeListKind kind)
{
  char *words = NULL;

  if(kind == WPE_LISTKIND_FUNCTIONS)
    words = "Functions:";
  else if(kind == WPE_LISTKIND_FOUND)
    words = "Directories:";
  if(words == NULL)
    return;
  e_pr_str(x, f->a.y + 2, words, f->fb->nt.fb, 0, 1, f->fb->nsnt.fb, f->fb->nt.fb);
}

/**
 * e_list_window_geometry - A list window's size and place for the screen as it is now.
 * @f: the list window.
 *
 * What the user gets: the window stands where it always did, and on a screen
 * too small for that it is moved and cut to the screen, so its title, its
 * names and its buttons are in view.
 */
void e_list_window_geometry(FENSTER *f)
{
  int w = LIST_W < MAXSCOL - 1 ? LIST_W : MAXSCOL - 1;
  int h = LIST_H < MAXSLNS - 3 ? LIST_H : MAXSLNS - 3;
  int ax, ay;

  ax = LIST_X < MAXSCOL - 1 - w ? LIST_X : MAXSCOL - 1 - w;
  ay = LIST_Y < MAXSLNS - 2 - h ? LIST_Y : MAXSLNS - 2 - h;    /* h leaves row 1 at least */
  f->a = e_set_pnt(ax, ay);
  f->e = e_set_pnt(ax + w, ay + h);
}

/** e_list_top_button - The uppermost button a window of this kind has. */
static E_ListButton e_list_top_button(WpeListKind kind)
{
  if(kind == WPE_LISTKIND_PROJECT_FILES)
    return(E_LIST_BUTTON_OPTIONS);
  if(wpe_listsel_is_sealed_kind(kind))
    return(E_LIST_BUTTON_ADD);
  return(E_LIST_BUTTON_SHOW);
}

/**
 * e_list_button_row - The row a button of a list window stands on.
 * @f: the list window; @button: which one.
 *
 * What the user gets: the buttons stand a row apart where the window has the
 * rows, and close together in a low one, so they can be seen and clicked.
 * The drawing and the mouse both ask here.
 * Return: the screen row, or -1 when the window has no row for it.
 */
int e_list_button_row(const FENSTER *f, E_ListButton button)
{
  int apart = f->e.y - 2 * (int)e_list_top_button(e_window_list_kind(f)) > f->a.y;
  int row = f->e.y - (apart ? 2 : 1) * (int)button;

  return(row > f->a.y ? row : -1);
}

/** e_list_draw_button - Draw one button of a list window, where it has a row. */
static void e_list_draw_button(FENSTER *f, E_ListButton button, char *words, int hot)
{
  int row = e_list_button_row(f, button);

  if(row >= 0)
    e_pr_str((f->e.x - 9), row, words, f->fb->nz.fb, hot, -1,
             f->fb->ns.fb, f->fb->nt.fb);
}

/* The frame title of the next Save As dialog, set by WpeSaveAsManagerTitled
   and taken (then cleared) by WpeCreateFileManager; NULL: "File-Manager". */
static char *WpeSaveAsTitleNext = NULL;

static int e_execute_file(const char *name);
static int fm_may_open(ECNT *cn);
static char *fm_folder_to_return_to(ECNT *cn, FENSTER *f, const FLBFFR *b);

/** fm_start_state - What a File Manager is before anything is chosen: no project picker, keys in Name. */
static void fm_start_state(FLBFFR *b)
{
  b->prj_sel = FM_PRJ_NONE;
  b->side = FM_SIDE_FILES;
  b->one_list = 0;                              /* until the window is drawn */
}

int WpeCreateFileManager(int sw, ECNT *cn, char *dirct)
{
  extern char    *e_hlp_str[];
  extern WOPT    *fblst, *rblst, *wblst, *xblst, *sblst, *ablst;
  FENSTER        *f;
  int             i, j;
  FLBFFR         *b;
  int             allocate_size;  /* inital memory size for allocation */
  char           *sfile;

  if(!fm_may_open(cn))
    return(-1);

  /* search for a not used window ID number (j) */
  for(j = 1; j <= MAXEDT; j++)
  {
    for(i = 1; i <= cn->mxedt && cn->edt[i] != j; i++)
      ;
    if(i > cn->mxedt)
      break;
  }

  /* change the shape of the mouse :-) */
  WpeMouseChangeShape(WpeWorkingShape);

  /* currently active window, 
     one more window in the system, 
     its number is j */
  cn->curedt = j;
  (cn->mxedt)++;
  cn->edt[cn->mxedt] = j;
  e_window_stack_changed();      /* a window came to the front */

  /* allocate window structure */
  if((f = (FENSTER *)MALLOC(sizeof(FENSTER))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  wpe_write_identity_forget(&f->file_id);
  wpe_write_copies_forget(&f->copies);
  wpe_write_window_state_forget(f);
  e_window_held_forget(f);   /* the kind's owner makes its block on first hold */

  /* allocate the File Manager's lists, which the window holds through the
     kind's owner (e_window_hold_files) and never as a text buffer */
  if((b = MALLOC(sizeof(FLBFFR))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  wpe_field_memory_forget(&b->name_mem);
  wpe_field_memory_forget(&b->dir_mem);

  f->fb = cn->fb;
  cn->f[cn->mxedt] = f;        /* store the window structure at appropriate place */
  e_fm_centered_geometry(f);   /* centred, grows with the terminal (capped) */
  f->winnum = cn->curedt;
  f->dtmd = DTMD_FILEMANAGER;
  f->save = 0;
  f->zoom = 0;
  f->placed_by_user = 0;
  f->ed = cn;
  f->c_sw = NULL;
  f->c_st = NULL;
  f->pic = NULL;
  if(sw == 6)
  {
    sw = 0;
    f->datnam = "Wastebasket";
    f->save = 1;
  }
  else if(sw == 5)
    f->datnam = "Add Files to Project";  /* add-to-project mode */
  else
    f->datnam = "File-Manager";  /* window header text */
  /* a Save As for something that is not a file says what it saves */
  if(sw == 4 && WpeSaveAsTitleNext)
    f->datnam = WpeSaveAsTitleNext;
  WpeSaveAsTitleNext = NULL;

  /* status line text for different mode */
  if(sw == 0)
  {
    f->blst = fblst;
    f->nblst = 8;
  }
  else if(sw == 1)
  {
    f->blst = rblst;
    f->nblst = 4;
  }
  else if(sw == 2)
  {
    f->blst = wblst;
    f->nblst = 4;
  }
  else if(sw == 3)
  {
    f->blst = xblst;
    f->nblst = 4;
  }
  else if(sw == 4)
  {
    f->blst = sblst;
    f->nblst = 5;
  }
  else if(sw == 5)
  {
    f->blst = ablst;
    f->nblst = 4;
  }

  if(sw == 3)
    f->hlp_str = e_hlp_str[5];
  else
    f->hlp_str = e_hlp_str[4];

  if(!dirct || dirct[0] == '\0')
  {
    /* no working directory has been given */
    f->dirct = WpeGetCurrentDir(cn);
  }
  else
  {
    /* working directory is given, copy it over */
    allocate_size = strlen(dirct);
    if((f->dirct = MALLOC(allocate_size+1)) == NULL)
      e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

    strcpy(f->dirct, dirct);
  }

  strcpy(f->fd.search, "");
  strcpy(f->fd.replace, "");
  strcpy(f->fd.file, SUDIR);
  f->fd.dirct = WpeStrdup(f->dirct);

  f->fd.sw = 16;
  f->fd.sn = 0;
  f->fd.rn = 0;

  /* The window holds the File Manager's own lists, recorded as such by the
     kind's owner: from here on no command can read them as a file's text,
     and the window has no view state to read either. */
  if(!e_window_hold_files(f, b))
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  /* the Name field takes a whole path, as the FIND structure's file does */
  if((b->rdfile = MALLOC(WPE_PATH_SIZE)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  strcpy(b->rdfile, f->fd.file);               /* find file pattern */

  b->sw = sw;

  /* Open-Project mode: filter to *.prj and tag this manager so that
     selecting a file opens it as the project (see WpeHandleFileManager). */
  fm_start_state(b);
  {
    extern int e_prj_select_pending, e_prj_new_pending;
    if (sw == 0 && e_prj_new_pending)
    {
      strcpy(b->rdfile, "*.prj");
      b->prj_sel = FM_PRJ_NEW;
      e_prj_new_pending = 0;
      f->datnam = "New Project";
    }
    else if (sw == 0 && e_prj_select_pending)
    {
      strcpy(b->rdfile, "*.prj");
      b->prj_sel = FM_PRJ_OPEN;
      e_prj_select_pending = 0;
      f->datnam = "Select Project";
    }
  }

  /* window for files */
  if((b->fw = MALLOC(sizeof(FLWND))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  /* window for directory */
  if((b->dw = MALLOC(sizeof(FLWND))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  b->fw->names = b->dw->names = NULL;
  b->fw->stopped = b->dw->stopped = 0;     /* the first reads say whether a list was stopped */


  /* determine current directory */
  b->cd = WpeCreateWorkingDirTree(f->save, cn);
  /* it is necessary to do this, because the file manager may not be
     in the appropriate directory here */
  if((sfile = wpe_path_join_dup(f->dirct, SUDIR)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  /* find all other directories in the current */
  b->dd = WpeFolderTreeRead(f, b, sfile);
  FREE(sfile);
  /* setup the drawing in the dir tree window */
  b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);

  i = wpe_fm_flopt(f) & FM_SHOW_HIDDEN_FILES ? 1 : 0;
  if(sw == 3)
    i |= 2;

  /* finds all files matching the pattern */
  if((sfile = wpe_path_join_dup(f->dirct, b->rdfile)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  /* setup the drawing in the file list window */
  WpeFileListFill(&b->df, b->fw, sfile, i, wpe_fm_flopt(f) >> 9, cn);

  FREE(sfile);

  /* file box - geometry and vertical slider settings */
  b->fw->mxa = f->a.x;
  b->fw->mxe = f->e.x;
  b->fw->mya = f->a.y;
  b->fw->mye = f->e.y;
  b->fw->xa = f->e.x - 33;
  b->fw->xe = f->e.x - 17;
  b->fw->ya = f->a.y + 6;
  b->fw->ye = f->a.y + 17;
  b->fw->f = f;
  b->fw->ia = b->fw->nf = b->fw->nxfo = b->fw->nyfo = b->dw->nxfo = 0;
  b->fw->srcha = b->fw->ja = 12;

  /* directory box - geometry and vertical slider settings */
  b->dw->mxa = f->a.x;
  b->dw->mxe = f->e.x;
  b->dw->mya = f->a.y;
  b->dw->mye = f->e.y;
  b->dw->xa = f->a.x + 3;
  b->dw->xe = f->a.x + 28;
  b->dw->ya = f->a.y + 6;
  b->dw->ye = f->a.y + 17;
  b->dw->f = f;
  b->dw->srcha = -1;
  b->dw->nyfo = fm_tree_to_current(b);
  b->tree_unplaced = 1;

  if(cn->mxedt > 1)
    e_ed_rahmen(cn->f[cn->mxedt - 1], 0);

  e_firstl(f, 1);

  /* basically it draws the window out */
  WpeDrawFileManager(f);

  /* restore the shape of the mouse */
  WpeMouseRestoreShape();
  return(0);
}

/* Draw one bottom-row key hint (e.g. "Esc:Cancel") in the File Manager's
   plain hint colour. Hides the e_pr_str colour boilerplate so the call sites
   read as "put this hint here". */
static void e_fm_key_hint(FENSTER *f, int x, int y, char *text)
{
  int col = f->fb->nt.fb;

  e_pr_str(x, y, text, col, -1, -1, col, col);
}

#define FM_LABEL_ROW 5          /* the row, below the top of the window, of "Files:" and "DirTree:" */
#define FM_LABEL_CELLS_MAX 24   /* the longest label, "DirTree (stopped):", with room to spare */
#define FM_LABEL_GAP 1          /* the blank between the tree's label and the files' */

static int fm_label_row(const FENSTER *f)
{
  return(f->a.y + (fm_is_low(f) ? 1 : FM_LABEL_ROW));
}

/**
 * fm_label_draw - Put the label of one list at its place, after the old one is blanked.
 * @f: the File Manager; @x: the column the label starts at; @limit: the cells it may use, up to the next list or
 * the frame; @plain, @stopped: its two words; @is_stopped: which the list's last read earned; @hot: the letter of
 * the label that is its key.
 *
 * What the user gets: the label says "(stopped)" while the list is not whole and "Files:" again after a whole
 * read; the stopped words are the longer, so they are blanked first and no end of them stays.  On a narrow
 * window a label stays inside its own cells: it was blanked and drawn past them, over the other list's label
 * and the frame, so "Files:" came out as ":" and the right edge was gone.
 */
static void fm_label_draw(FENSTER *f, int x, int limit, const char *plain, const char *stopped, int is_stopped,
                          int hot)
{
  char shown[WPE_FIT_SIZE(FM_LABEL_CELLS_MAX)];
  const char *label = plain;
  int i, room = (int)strlen(stopped);

  if(is_stopped)
    label = stopped;
  if(room > limit)
    room = limit;
  for(i = 0; i < room; i++)
    e_pr_char(x + i, fm_label_row(f), ' ', f->fb->nt.fb);
  (void)wpe_fit_start(shown, sizeof shown, label, room);
  (void)e_pr_text(x, fm_label_row(f), shown,f->fb->nt.fb, 0, hot, f->fb->nsnt.fb);
}

static int fm_label_end(const FENSTER *f, const FLBFFR *b);

/** fm_side_shown - Is this side of the File Manager on the screen? */
static int fm_side_shown(const FLBFFR *b, int side)
{
  return(!b->one_list || b->side == side);
}

/**
 * WpeDrawFileManagerLabels - Draw the labels of the file list and of the folder tree as their last read left them.
 * @f: the File Manager; @b: its lists.
 *
 * The one place the labels are drawn: the whole File Manager draws them through it, and so does every pass of
 * its loop, so a list read again (after Attributes, MKdir, Remove) says at once whether it is whole.
 */
static void WpeDrawFileManagerLabels(FENSTER *f, FLBFFR *b)
{
  /* Side by side a label ends before the other list; alone it has the row to the frame. */
  int end = b->one_list ? fm_label_end(f, b) : f->e.x - f->a.x;
  int tree_end = b->one_list ? end : b->xfa - FM_LABEL_GAP;

  if(!fm_has_labels(f))
    return;                                        /* the field has that row */
  if(fm_side_shown(b, FM_SIDE_FILES))
    fm_label_draw(f, f->a.x + b->xfa, end - b->xfa, FM_FILES_LABEL, FM_FILES_STOPPED, b->fw->stopped, 0);
  if(fm_side_shown(b, FM_SIDE_TREE))
    fm_label_draw(f, f->a.x + b->xda, tree_end - b->xda, FM_TREE_LABEL, FM_TREE_STOPPED_LABEL,
                  b->dw->stopped, 3);
}

#define FM_HINT_LEFT   4        /* the column of the first hint, from the window's left edge */
#define FM_HINT_GAP    3        /* the blanks between two hints */
#define FM_HINT_GAP_TIGHT 2     /* one blank less where the words would not keep off the frame */
#define FM_HINT_PAD    1        /* the blank e_pr_str puts after a word, kept off the frame */
#define FM_HINTS_MAX   6
#define FM_HINT_ROWS_SHORT 17   /* a screen of this many rows or fewer has no row for the hints: they stand on the frame */

/** One word that names a key of the File Manager at the bottom of its window. */
typedef struct {
  const char *text;
  int         button;           /* drawn as a button, with its letter lit; else as plain text */
  int         hot;              /* the lit letter of a button */
  int         rank;             /* 0 is the last to go when the window is too narrow for all of them */
  int         key;              /* the key a click on the word gives, 0 for none */
  int         shown;
  int         x;                /* the column of its first cell, when shown */
} FmHint;

/** fm_swap_hint - The word that names the key of the list that is away. */
static FmHint fm_swap_hint(const FLBFFR *b)
{
  if(b->side == FM_SIDE_FILES)
    return((FmHint){ "Alt-T:Tree", 0, 0, 2, AltT, 0, 0 });
  return((FmHint){ "Alt-F:Files", 0, 0, 2, AltF, 0, 0 });
}

/**
 * fm_hints_collect - The hints this window has, in the order they stand.
 * @b: the window's lists, which say what kind of window it is; @h: receives them.
 * Return: how many.
 *
 * What the user gets: Cancel (or Done), ChDir and the window's own action (Read, Save, Execute, Select ...),
 * and for the File Manager itself MKdir and Attributes.  The action and Cancel are the last to go when the
 * window is narrow, then ChDir.
 */
static int fm_hints_collect(const FLBFFR *b, FmHint *h)
{
  const char *action = NULL;
  int n = 0, action_key = 0;

  h[n++] = (FmHint){ b->sw == 5 ? "Esc:Done" : "Esc:Cancel", 0, 0, 1, WPE_ESC, 0, 0 };
  if(b->one_list)                        /* the way to the list that is away comes before ChDir */
    h[n++] = fm_swap_hint(b);
  h[n++] = (FmHint){ "Alt-C:ChDir", 0, 0, 3, AltC, 0, 0 };
  if(b->sw == 1)
  {
    action = "Alt-R:Read";
    action_key = AltR;
  }
  else if(b->sw == 2)
  {
    action = "Alt-W:Write";
    action_key = AltW;
  }
  else if(b->sw == 4)
  {
    action = "Alt-S:Save";
    action_key = AltS;
  }
  else if(b->sw == 3)
  {
    action = "Alt-E:Exec";
    action_key = AltE;
  }
  else if(b->sw == 5)
  {
    action = "Enter:Add";
    action_key = AltA;
  }
  else if(b->sw == 0 && b->prj_sel == FM_PRJ_NEW)
    action = "Enter:Create";             /* Enter on the typed name creates the project */
  else if(b->sw == 0 && b->prj_sel)
    action = "Enter:Select File";        /* Enter moves into the file list to pick a .prj */
  if(action != NULL)
    h[n++] = (FmHint){ action, 0, 0, 0, action_key, 0, 0 };
  else if(b->sw == 0)
  {
    h[n++] = (FmHint){ "MKdir", 1, 1, 4, AltK, 0, 0 };
    h[n++] = (FmHint){ "Attributes", 1, 0, 5, AltA, 0, 0 };
  }
  return(n);
}

/**
 * fm_hints_pack - Choose the hints that fit whole.
 * @h: the hints; @n: how many; @room: the cells the row has; @gap: the blanks between two.
 *
 * What the user gets: a hint is shown whole or not at all; the ones that go are the lowest in rank, so the
 * window's action and Cancel stay as long as anything does.  Their keys work whether they are shown or not.
 */
static void fm_hints_pack(FmHint *h, int n, int room, int gap)
{
  int cells[FM_HINTS_MAX], ranks[FM_HINTS_MAX], shown[FM_HINTS_MAX], i;

  for(i = 0; i < n; i++)
  {
    cells[i] = (int)strlen(h[i].text);
    ranks[i] = h[i].rank;
  }
  (void)wpe_fit_pack_by_rank(cells, ranks, n, room, gap, shown);
  for(i = 0; i < n; i++)
    h[i].shown = shown[i];
}

/** fm_hints_cells - The cells from the first shown hint to the end of the last, @gap blanks between two. */
static int fm_hints_cells(const FmHint *h, int n, int gap)
{
  int i, cells = 0;

  for(i = 0; i < n; i++)
    if(h[i].shown)
      cells += (cells ? gap : 0) + (int)strlen(h[i].text);
  return(cells);
}

/**
 * fm_hints_fit - Choose the hints of the row and the blanks between them.
 * @h: the hints; @n: how many; @room: the cells from the first hint's column to the frame;
 * @one_list: the window shows one list.
 * Return: the blanks between two hints.
 *
 * What the user gets: the frame stays whole.  Words that would end on it, their last blank over it, stand
 * one blank closer instead, as they do in the narrow window that shows one list.
 */
static int fm_hints_fit(FmHint *h, int n, int room, int one_list)
{
  if(!one_list)
  {
    fm_hints_pack(h, n, room, FM_HINT_GAP);
    if(fm_hints_cells(h, n, FM_HINT_GAP) <= room - FM_HINT_PAD)
      return(FM_HINT_GAP);
  }
  fm_hints_pack(h, n, room - FM_HINT_PAD, FM_HINT_GAP_TIGHT);
  return(FM_HINT_GAP_TIGHT);
}

/**
 * fm_hints_place - The hints of this window with their places: the one place the drawing and the mouse ask.
 * @f: the File Manager; @b: its lists; @h: receives them, the shown ones with their column.
 * Return: how many hints there are.
 *
 * What the user gets: the word a click lands on is the word that is drawn there, at every size.
 */
static int fm_hints_place(const FENSTER *f, const FLBFFR *b, FmHint *h)
{
  int n = fm_hints_collect(b, h), i, x = f->a.x + FM_HINT_LEFT;
  int gap = fm_hints_fit(h, n, f->e.x - f->a.x - FM_HINT_LEFT, b->one_list);

  for(i = 0; i < n; i++)
  {
    if(!h[i].shown)
      continue;
    h[i].x = x;
    x += (int)strlen(h[i].text) + gap;
  }
  return(n);
}

/**
 * fm_hint_geometry - The row of the hints and how far above the lower edge the lists end.
 * @f: the File Manager; @b: its lists; @by: receives the lists' distance from the edge.
 * Return: the screen row of the hints, 0 when the window has no row for them.
 *
 * On a screen of 17 rows or fewer the hints take the last row inside the frame, when the window is high
 * enough, and the lists end a row higher.
 */
static int fm_hint_geometry(const FENSTER *f, const FLBFFR *b, int *by)
{
  int key_y = 0;

  *by = 4;
  if(NUM_LINES_ON_SCREEN <= FM_HINT_ROWS_SHORT)
  {
    *by = FM_SHORT_LIST_BELOW - 2;   /* no row of keys: the lists end a row above the edge */
    if(f->e.y - f->a.y > FM_LEAST_H)
    {
      *by = 0;                       /* the keys take the last row inside the frame, the lists end a row higher */
      key_y = f->e.y - 1;
    }
    return(key_y);
  }
  if(b->sw != 0 || NUM_LINES_ON_SCREEN <= 19)
    *by = 2;
  return(f->e.y - *by);
}

/**
 * fm_swap_place - Where the word for the other list stands, in a window that shows one.
 * @f: the File Manager; @b: its lists; @word: receives the word with its column.
 * Return: the screen row: the row of the hints when the word has its place there, else the row of the list's
 * label, at its right end, which every window has.
 */
static int fm_swap_place(const FENSTER *f, const FLBFFR *b, FmHint *word)
{
  FmHint h[FM_HINTS_MAX];
  int by, n, i, key_y = fm_hint_geometry(f, b, &by);

  *word = fm_swap_hint(b);
  if(key_y > 0)
  {
    n = fm_hints_place(f, b, h);
    for(i = 0; i < n; i++)
      if(h[i].shown && h[i].key == word->key)
      {
        word->x = h[i].x;
        return(key_y);
      }
  }
  word->x = f->e.x - 1 - (int)strlen(word->text);
  return(fm_label_row(f));                  /* the field's row where there is no label: the field ends before it */
}

/** fm_swap_draw - Name the key of the list that is away, when one is. */
static void fm_swap_draw(FENSTER *f, const FLBFFR *b)
{
  FmHint word;
  int y;

  if(!b->one_list)
    return;
  y = fm_swap_place(f, b, &word);
  e_fm_key_hint(f, word.x, y, (char *)word.text);
}

/** fm_label_end - The column a lone list's label stops before: the word on its row, else the frame. */
static int fm_label_end(const FENSTER *f, const FLBFFR *b)
{
  FmHint word;

  if(fm_swap_place(f, b, &word) == fm_label_row(f))
    return(word.x - f->a.x - FM_LABEL_GAP);
  return(f->e.x - f->a.x);
}

/**
 * WpeFileManagerHintKey - The key of the hint that stands on a cell of the File Manager, if any.
 * @f: the File Manager; @x, @y: a screen cell, as the mouse gives it.
 * Return: the key the word names, 0 when the cell is no word that a click answers.
 *
 * What the user gets: a click on "Alt-S:Save" in a narrow Save As saves, where it stands, and a hint that went
 * for want of room answers no click.
 */
int WpeFileManagerHintKey(FENSTER *f, int x, int y)
{
  FLBFFR *b = e_window_files(f);
  FmHint h[FM_HINTS_MAX];
  int by, n, i, key_y = fm_hint_geometry(f, b, &by);
  FmHint word;

  if(b->one_list && y == fm_swap_place(f, b, &word) && x >= word.x && x < word.x + (int)strlen(word.text))
    return(word.key);
  if(key_y <= 0 || y != key_y)
    return(0);
  n = fm_hints_place(f, b, h);
  for(i = 0; i < n; i++)
    if(h[i].shown && x >= h[i].x && x < h[i].x + (int)strlen(h[i].text))
      return(h[i].key);
  return(0);
}

/**
 * fm_hints_draw - Put the hints that fit on one row of the window.
 * @f: the File Manager; @b: its lists; @y: the row.
 */
static void fm_hints_draw(FENSTER *f, const FLBFFR *b, int y)
{
  FmHint h[FM_HINTS_MAX];
  int n = fm_hints_place(f, b, h), i;

  for(i = 0; i < n; i++)
  {
    if(!h[i].shown)
      continue;
    if(h[i].button)
      e_pr_str(h[i].x, y, (char *)h[i].text, f->fb->nz.fb, h[i].hot, -1, f->fb->ns.fb, f->fb->nt.fb);
    else
      e_fm_key_hint(f, h[i].x, y, (char *)h[i].text);
  }
}

#define FM_LEAST_LIST_CELLS 16   /* a list narrower than this shows too little of a name */
#define FM_ONE_LIST_X        2   /* the column of the list that has the window to itself */

/**
 * fm_place_columns - The columns of the two sides: side by side, or one of them over the whole window.
 * @f: the File Manager; @b: its lists, which receive the columns and widths.
 *
 * What the user gets: where two lists would each be too narrow to read a name (a screen under 40 columns),
 * the list the keys are in takes the window.  The side that is away has a width under 0, so neither the
 * mouse nor a drawing finds it.
 */
static void fm_place_columns(const FENSTER *f, FLBFFR *b)
{
  int             bx1 = 1, bx2 = 1, bx3 = 1;

  if(NUM_COLS_ON_SCREEN < 45)
    bx3 = 0;
  if(NUM_COLS_ON_SCREEN < 44)
    bx2 = 0;
  if(NUM_COLS_ON_SCREEN < 43)
    bx1 = 0;
  b->xfd = (NUM_COLS_ON_SCREEN - bx1 - bx2 - bx3 - 6) / 2;
  b->xdd = NUM_COLS_ON_SCREEN - bx1 - bx2 - bx3 - b->xfd - 6;
  b->xda = 2 + bx1;
  b->xfa = 4 + bx1 + bx2 + b->xdd;
  b->one_list = b->xfd < FM_LEAST_LIST_CELLS;
  if(!b->one_list)
    return;
  b->xda = b->xfa = FM_ONE_LIST_X;
  b->xfd = b->xdd = NUM_COLS_ON_SCREEN - 2 * FM_ONE_LIST_X;
  if(!fm_has_labels(f))      /* the word for the other list stands on the field's row, the field ends before */
    b->xfd = b->xdd = b->xfd - (int)strlen(fm_swap_hint(b).text) - 2 * FM_LABEL_GAP;
  if(b->side == FM_SIDE_TREE)
    b->xfd = -1;
  else
    b->xdd = -1;
}

/** fm_draw_field - A side's entry field, under its title where the window has the row. */
static void fm_draw_field(FENSTER *f, int x, int cells, char *title, char *text)
{
  if(!fm_is_low(f))
    e_pr_str(f->a.x + x, f->a.y + FM_TITLE_ROW, title, f->fb->nt.fb, 0, 1, f->fb->nsnt.fb, f->fb->nt.fb);
  e_schr_nchar_wsv(text, f->a.x + x, e_fm_field_row(f), 0, cells + 1, f->fb->fr.fb, f->fb->fz.fb);
}

/**
 * fm_place_list - Give a list its rectangle, and draw it with its scroll bars when its side is shown.
 * @f: the File Manager; @b: its lists; @lw: the one of them; @x, @cells: its column and width, under 0
 * when it is away; @bottom: its last row.
 */
static void fm_place_list(FENSTER *f, FLBFFR *b, FLWND *lw, int x, int cells, int bottom)
{
  lw->mxa = f->a.x;
  lw->mxe = f->e.x;
  lw->mya = f->a.y;
  lw->mye = f->e.y;
  lw->xa = f->a.x + x;
  lw->xe = lw->xa + cells;
  lw->ya = fm_list_top(f);
  lw->ye = fm_is_low(f) ? f->e.y : bottom;       /* a low window's lists run down to the frame */
  if(cells < 0)
    return;
  if(b->tree_unplaced && lw == b->dw)            /* the first time its size is known */
  {
    b->tree_unplaced = 0;
    fm_tree_to_current(b);
  }
  e_mouse_bar(lw->xe, lw->ya, lw->ye - lw->ya, 0, lw->f->fb->em.fb);
  e_mouse_bar(lw->xa, lw->ye, lw->xe - lw->xa, 1, lw->f->fb->em.fb);
  e_pr_file_window(lw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
}

/**
 * fm_follow_side - Show the side the keys go to.
 * @f: the File Manager; @b: its lists; @c: the key that names the field or list they go to next.
 *
 * What the user gets: in a window that shows one list, Alt-T, Alt-D, Alt-F, Alt-N, Tab and a click that go
 * to the other side bring it up.
 */
static void fm_follow_side(FENSTER *f, FLBFFR *b, int c)
{
  int side = b->side;

  if(c == AltD || c == AltT)
    side = FM_SIDE_TREE;
  else if(c == AltN || c == AltF)
    side = FM_SIDE_FILES;
  if(side == b->side)
    return;
  b->side = side;
  if(b->one_list)
    WpeDrawFileManager(f);
}

/**
 * fm_show_lists - The lists as they are before the next key.
 * @f: the File Manager; @b: its lists; @c: the key that is answered next.
 */
static void fm_show_lists(FENSTER *f, FLBFFR *b, int c)
{
  fm_follow_side(f, b, c);
  e_pr_file_window(b->fw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
  e_pr_file_window(b->dw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
  WpeDrawFileManagerLabels(f, b);
}

/* drawing out the file-manager,
   first buttons, than the dir tree and file list */
int WpeDrawFileManager(FENSTER * f)
{
  FLBFFR         *b = e_window_files(f);
  int             i, j;
  int             by, key_y;

  fm_place_columns(f, b);
  for(j = f->a.y + 1; j < f->e.y; j++)
    for(i = f->a.x + 1; i < f->e.x; i++)
      e_pr_char(i, j, ' ', f->fb->nt.fb);

  key_y = fm_hint_geometry(f, b, &by);
  if(key_y > 0)
    fm_hints_draw(f, b, key_y);
  if(b->sw == 0 && !b->prj_sel && NUM_LINES_ON_SCREEN > 19)
  {
    e_pr_str((f->a.x + 4), f->e.y - 2, "Move", f->fb->nz.fb, 0, -1,
             f->fb->ns.fb, f->fb->nt.fb);

    if(NUM_COLS_ON_SCREEN >= 21)
      e_pr_str((f->a.x + 13), f->e.y - 2, "Remove", f->fb->nz.fb, 0, -1,
               f->fb->ns.fb, f->fb->nt.fb);

    if(NUM_COLS_ON_SCREEN >= 30)
      e_pr_str((f->a.x + 24), f->e.y - 2, "Link", f->fb->nz.fb, 0, -1,
               f->fb->ns.fb, f->fb->nt.fb);

    if(NUM_COLS_ON_SCREEN >= 39)
      e_pr_str((f->a.x + 33), f->e.y - 2, "COpy", f->fb->nz.fb, 1, -1,
               f->fb->ns.fb, f->fb->nt.fb);

    if(NUM_COLS_ON_SCREEN >= 48)
      e_pr_str((f->a.x + 42), f->e.y - 2, "Edit", f->fb->nz.fb, 0, -1,
               f->fb->ns.fb, f->fb->nt.fb);

  }
  if(fm_side_shown(b, FM_SIDE_FILES))
    fm_draw_field(f, b->xfa, b->xfd, "Name:", b->rdfile);
  if(fm_side_shown(b, FM_SIDE_TREE))
    fm_draw_field(f, b->xda, b->xdd, "Directory:", f->dirct);
  WpeDrawFileManagerLabels(f, b);
  fm_swap_draw(f, b);
  fm_place_list(f, b, b->fw, b->xfa, b->xfd, f->e.y - 2 - by);
  fm_place_list(f, b, b->dw, b->xda, b->xdd, f->e.y - 2 - by);
  return(0);
}

/* tries to find the required style file manager */
int WpeCallFileManager(int sw, FENSTER * f)
{
  int             i, ret;
  FLBFFR         *b;

  for(i = f->ed->mxedt; i > 0; i--)
    if(f->ed->f[i]->dtmd == DTMD_FILEMANAGER)     /* check only file manager windows */
    {
      b = e_window_files(f->ed->f[i]);
      /* open/new file manager and it is not in save mode */
      if(sw == 0 && b->sw == sw && f->ed->f[i]->save != 1)
        break;
      /* wastebasket mode required, 
         the window is "open/new" file manager and save mode turned on */
      else if(sw == 6 && b->sw == 0 && f->ed->f[i]->save == 1)
        break;
      /* not open/new or wastebasket filemanager and it is the required style */
      else if(sw != 0 && sw != 6 && b->sw == sw)
        break;
    }

  if(i <= 0) /* we did not find the required style file-manager */
  {
    if(sw == 6) /* wastebasket mode */
    {
      char *tmp;

      if ((tmp = WpeWastebasketDir(f->ed)))
      {
        ret = WpeCreateFileManager(sw, f->ed, tmp);
        FREE(tmp);
        return(ret);
      }
      else
        return 0;                /* Error -- no wastebasket, said */
    }
    /* create the required style file manager */
    return(WpeCreateFileManager(sw, f->ed, ""));
  }
  /* switch to the found file manager */
  e_switch_window(f->ed->edt[i], f);
  return(0);
}

/* It will always create a new file manager */
int WpeManagerFirst(FENSTER * f)
{
  return(WpeCreateFileManager(0, f->ed, ""));
}

/* try to find an "open/new" style file manager or create one */
int WpeManager(FENSTER * f)
{
  return(WpeCallFileManager(0, f));
}

/* try to find an "execute" style file manager or create one */
int WpeExecuteManager(FENSTER * f)
{
  return(WpeCallFileManager(3, f));
}

/* try to find a "save as" style file manager or create one */
int WpeSaveAsManager(FENSTER * f)
{
#ifdef WPE_AI
  /* the AI pane saves its transcript: the same dialog, under its own title */
  if(wpe_ai_is_pane(f))
    return(wpe_ai_pane_save_as(f));
#endif
  return(WpeCreateFileManager(4, f->ed, ""));
}

/**
 * WpeSaveAsManagerTitled - Open the Save As dialog under the frame title @title.
 * @f: the window whose content is to be saved; @title: a string that outlives
 *     the dialog (a literal).
 *
 * A window that is not a plain file (the assistant's transcript) is saved
 * through the same dialog the user knows, and the title says what is being
 * saved.  Return: what WpeCreateFileManager returned.
 */
int WpeSaveAsManagerTitled(FENSTER * f, char *title)
{
  WpeSaveAsTitleNext = title;
  return(WpeCreateFileManager(4, f->ed, ""));
}

/**
 * WpeSaveAsIsTranscript - Is this Save As confirmation for the AI pane?
 * @b: the file manager's state; @fe: the window being saved.
 *
 * The pane is read-only and backs no file, so the dialog writes its
 * transcript instead of refusing the name in silence.  Always 0 in a build
 * without the assistant.
 */
static int WpeSaveAsIsTranscript(FLBFFR *b, FENSTER *fe)
{
#ifdef WPE_AI
  return(b->sw == 4 && fe && wpe_ai_is_pane(fe));
#else
  return(0);
#endif
}

/**
 * fm_stand_at_home - Put the editor in the home folder, the last place left
 * to stand when the folder it was in or asked for cannot be entered.
 * @cn: the desktop.
 *
 * Relative names then still mean something.  When even the home folder is
 * closed there is nowhere left to stand, no reason can be said, and the
 * editor ends with its message, as it always did.
 */
static void fm_stand_at_home(ECNT *cn)
{
  const char *home;

  if((home = getenv("HOME")) == NULL)
    e_error(e_msg[ERR_HOMEDIRACCESS], 1, cn->fb);
  if(chdir(home))
    e_error(e_msg[ERR_HOMEDIRACCESS], 1, cn->fb);
}

/**
 * fm_step_out_of_silent_folder - When the folder the editor stands in stopped
 * answering, stand in one that answers (the home, else the root).
 * Return: the folder left, to be freed, or NULL when it answers.
 */
static char *fm_step_out_of_silent_folder(ECNT *cn)
{
  char home[WPE_PATH_SIZE];
  char *was;

  if(cn->dirct == NULL || wpe_far_answers_asked(cn->dirct, WPE_FAR_ANSWER_MS))
    return(NULL);
  if(wpe_user_home(home, sizeof home) != 0 || !wpe_far_answers_asked(home, WPE_FAR_ANSWER_MS) || chdir(home) != 0)
  {
    if(chdir("/") != 0)
      fm_stand_at_home(cn);               /* not even the root: end as with no home */
  }
  was = cn->dirct;
  cn->dirct = WpeGetCurrentDir(cn);
  return(was);
}

/**
 * fm_leave_silent_folder - fm_step_out_of_silent_folder, saying which folder
 * did not answer.
 *
 * What the user gets: File Manager and Save As open although he started the
 * editor on a network folder that died, where the first look at it would put
 * the editor to sleep with its unsaved text.
 */
static void fm_leave_silent_folder(ECNT *cn)
{
  char *was = fm_step_out_of_silent_folder(cn);

  if(was == NULL)
    return;
  e_say_path_refused(cn->f[cn->mxedt], "folder", was, ETIMEDOUT);
  FREE(was);
}

/** fm_acts_in_the_folder - Does the key @c act on a name of the folder listed? */
static int fm_acts_in_the_folder(int c)
{
  static const int acts[] = { AltL, AltO, AltM, ENTF, AltR, AltE, AltW, AltS, EINFG, AltK, AltA };
  size_t i;

  for(i = 0; i < sizeof acts / sizeof acts[0]; i++)
    if(c == acts[i])
      return(1);
  return(0);
}

/**
 * fm_heed_silent_folder - Before the key @c acts on an entry of the list: has
 * its folder stopped answering since it was read?  Then say so once and stand
 * in one that answers.
 *
 * What the user gets: Enter, Remove, Move and the other actions do nothing to a
 * file of another folder and never put the editor to sleep.
 * Return: @c, or AltC (and the name field in *@back) to read the list again,
 * for the folder now stood in; *@back when Esc stopped the question to a slow
 * folder, so that the action is not begun.
 */
static int fm_heed_silent_folder(ECNT *cn, FENSTER *f, int c, int *back)
{
  WpeWork work;
  char   *was;

  if(!fm_acts_in_the_folder(c))
    return(c);
  e_work_begin(&work, FM_ASK_WHAT, WPE_WORK_DROPS_KEYS);
  was = fm_step_out_of_silent_folder(cn);
  if(fm_look_ends(f, &work) && was == NULL)
    return(*back);
  if(was == NULL)
    return(c);
  e_say_path_refused(f, "folder", was, ETIMEDOUT);
  FREE(was);
  FREE(f->dirct);
  f->dirct = WpeStrdup(cn->dirct);
  cn->dirct[0] = '\0';                    /* what the lists show is of no folder any more */
  *back = AltN;
  return(AltC);
}

/**
 * fm_may_open - May another File Manager window open?  Says why when not, and
 * leaves a working folder that stopped answering before the window looks at it.
 */
static int fm_may_open(ECNT *cn)
{
  if(cn->mxedt >= MAXEDT)
  {
    e_error(e_msg[ERR_MAXWINS], 0, cn->fb);
    return(0);
  }
  fm_leave_silent_folder(cn);
  return(1);
}

/**
 * fm_folder_to_return_to - The folder Save As and the project's window go back
 * to when they close (NULL: they stay where they walked).  The folder may have
 * stopped answering since the window opened, so it is left first.
 */
static char *fm_folder_to_return_to(ECNT *cn, FENSTER *f, const FLBFFR *b)
{
  char *dir;

  fm_leave_silent_folder(cn);
  if(f->save != 1 && b->sw != 5)
    return(NULL);
  if((dir = MALLOC(strlen(f->ed->dirct) + 1)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  strcpy(dir, f->ed->dirct);
  return(dir);
}

/**
 * fm_change_folder - Move the editor into a folder, or say why it cannot.
 * @cn: the desktop; @f: the window the box opens over, or NULL for the one
 * on top; @dir: the folder.
 *
 * The one place the file manager changes folder.  When the system refuses
 * (a folder closed to the user, a name that is a file, a link loop), the
 * user reads the folder and the system's reason in a box, and the editor
 * goes to the home folder so that its relative names still mean something.
 * When even the home folder is closed there is nowhere left to stand and the
 * editor ends with its message, as it always did.
 * Return: 1 when the editor stands in @dir, 0 when it does not.
 */
static int fm_change_folder(ECNT *cn, FENSTER *f, const char *dir)
{
  FENSTER *over = f;
  WpeWork  work;
  int      err, answers;

  if(over == NULL)
    over = cn->f[cn->mxedt];
  e_work_begin(&work, FM_ENTER_WHAT, WPE_WORK_DROPS_KEYS | (f == NULL ? WPE_WORK_WHOLE : 0));
  answers = wpe_far_answers_asked(dir, WPE_FAR_ANSWER_MS);
  if(e_work_finish())
  {
    e_work_end(&work);
    e_work_say_end(over, 1, FM_ENTER_STOPPED);
    return(0);
  }
  e_work_end(&work);
  if(!answers)
  {
    /* it stays where it is: going to sleep on the folder would take the unsaved text along */
    e_say_path_refused(over, "folder", dir, ETIMEDOUT);
    free(fm_step_out_of_silent_folder(cn));   /* one sentence for one key */
    return(0);
  }
  if(chdir(dir) == 0)
    return(1);
  err = errno;
  e_say_path_refused(over, "folder", dir, err);

  /* we cannot determine where we are, try the home */
  fm_stand_at_home(cn);
  return(0);
}

/* The options the Save As window works with: hidden files and folders shown, an existing file overwritten
   without a question, no wastebasket.  They belong to that window; the editor's own stay as the user set them. */
#define FM_SAVE_MODE_OPTIONS (FM_SHOW_HIDDEN_FILES | FM_SHOW_HIDDEN_DIRS | FM_MOVE_OVERWRITE | FM_REKURSIVE_ACTIONS)

/**
 * wpe_fm_flopt - The file options a File Manager window works with.
 * @f: the File Manager's window.
 * Return: the save mode's options for the Save As window, else the editor's.
 *
 * What the user gets: Save As overwrites and shows hidden files as it always did, and no other window,
 * question or quit sees those options: Remove still goes to the wastebasket and a copy still asks.
 */
int wpe_fm_flopt(const FENSTER *f)
{
  return((f->dtmd == DTMD_FILEMANAGER && f->save == 1) ? FM_SAVE_MODE_OPTIONS : f->ed->flopt);
}

/**
 * WpeFileManagerReturnHome - Put the editor back in the directory it was in.
 * @cn: the desktop; @svdir: the saved directory (freed and cleared), or NULL.
 *
 * The file manager walks the directory tree with chdir; once it closes, the
 * user's relative paths must mean what they meant before it opened.
 */
static void WpeFileManagerReturnHome(ECNT *cn, char **svdir)
{
  char *dirtmp;

  if(*svdir == NULL)
    return;
  fm_change_folder(cn, NULL, *svdir);
  dirtmp = WpeGetCurrentDir(cn);
  FREE(cn->dirct);
  cn->dirct = dirtmp;
  FREE(*svdir);
  *svdir = NULL;
}

/**
 * WpeSaveAsTranscript - Write the AI pane's transcript under @filen and close.
 * @f: the file manager; @fe: the pane; @svdir: what to restore.
 *
 * The transcript is written while the dialog's directory is still the
 * current one, so a relative name lands where the user was looking; the
 * dialog then closes and the status row says how the save went.
 */
static int WpeSaveAsTranscript(FENSTER *f, FENSTER *fe, char *filen, char **svdir)
{
  ECNT *cn = f->ed;

#ifdef WPE_AI
  wpe_ai_pane_write_transcript(fe, filen);
#endif
  WpeFileManagerReturnHome(cn, svdir);
  (void)e_window_close(f);
#ifdef WPE_AI
  wpe_ai_pane_report_save(fe);
#endif
  return(0);
}

/** Room for the overwrite question: a file name, its sentence and the line
    that names the special bits. */
#define WPE_OVERWRITE_QUESTION_MAX (WPE_NAME_SIZE + 384)

/**
 * WpeOverwriteBitsLine - One line of the overwrite question about special bits.
 * @out, @n: the room; @bits: the bits the line names; @stays: 0 for bits the
 * copy will not keep, 1 for bits it will keep because the user does not own
 * the file.
 *
 * "\nIt has the setgid bit; the copy will not keep that bit." or
 * "\nIt has the sticky bit; you do not own the file, so the copy will keep
 * that bit."  A file the user does not own can have both lines: the system
 * clears setuid and setgid on a write and refuses to clear sticky.
 */
static void WpeOverwriteBitsLine(char *out, size_t n, mode_t bits, int stays)
{
  char words[64];
  const char *them = ((bits & (bits - 1)) != 0 ? "those bits" : "that bit");

  wpe_write_bits_words(words, sizeof words, bits);
  if(stays)
    snprintf(out, n, "\nIt has the %s; you do not own the file, so the copy will keep %s.",
             words, them);
  else
    snprintf(out, n, "\nIt has the %s; the copy will not keep %s.", words, them);
}

/**
 * WpeOverwriteQuestion - The question asked before Save As or Write Block
 * replaces a file that exists.
 * @out, @n: the room; @filen: the file; @dropped: the special bits the file
 * has and the write will not give back, or 0; @stays: the special bits the
 * copy will keep because the user does not own the file, or 0.
 *
 * When the file is a setuid, setgid or sticky program the question says so,
 * so the user who is about to overwrite one with a copy learns that the
 * copy will not be a program, or that it will stay one, before the answer
 * and not after.
 */
static void WpeOverwriteQuestion(char *out, size_t n, const char *filen, mode_t dropped,
                                 mode_t stays)
{
  size_t used;

  snprintf(out, n, "%s already exists. Overwrite it?", filen);
  used = strlen(out);
  if(dropped != 0)
    WpeOverwriteBitsLine(out + used, n - used, dropped, 0);
  used = strlen(out);
  if(stays != 0)
    WpeOverwriteBitsLine(out + used, n - used, stays, 1);
}

/**
 * WpeOverwriteBits - What an overwrite of @filen would do to its special bits.
 * @b: the file manager's buffer (what it is for); @fe: the window being
 * saved; @filen: the file that exists; @drops, @stays: receive the bits the
 * copy will not keep and the bits it will keep (both 0 when the file has
 * none or is the window's own file: Save As onto itself keeps them).
 *
 * Save As and Write Block are asked alike; the owner of writing decides
 * which file is the window's own, by identity and not by name.  The
 * assistant's transcript is never a window's own file (the pane holds no
 * file), so writing it over a program is always a copy that loses the bits.
 */
static void WpeOverwriteBits(FLBFFR *b, FENSTER *fe, const char *filen, mode_t *drops,
                             mode_t *stays)
{
  if(WpeSaveAsIsTranscript(b, fe))
    wpe_write_overwrite_bits(filen, NULL, drops, stays);
  else if(b->sw == 4)
    wpe_write_overwrite_bits(filen, &fe->file_id, drops, stays);
  else
    wpe_write_overwrite_bits(filen, NULL, drops, stays);
}

/**
 * WpeAskOverwrite - Ask whether to replace the file the user picked.
 * @f: the file manager's window; @b: its buffer; @fe: the window being saved;
 * @filen: the file, which exists.
 * Return: the answer of the box: 'Y', 'N' or WPE_ESC.
 */
static int WpeAskOverwrite(FENSTER *f, FLBFFR *b, FENSTER *fe, const char *filen)
{
  char question[WPE_OVERWRITE_QUESTION_MAX];
  mode_t drops, stays;

  WpeOverwriteBits(b, fe, filen, &drops, &stays);
  WpeOverwriteQuestion(question, sizeof question, filen, drops, stays);
  return(e_message(1, question, f));
}

int e_prj_add_file_unique(FLWND *fw, char *ftmp, FENSTER *f)
{
  int i, row;
  char msg[256];

  for (i = 0; i < wpe_listsel_count(fw->df, 1); i++)
  {
    if (strcmp(wpe_listsel_entry(fw->df, i, 1), ftmp) == 0)
    {
      e_error("File already in project", 0, f->fb);
      FREE(ftmp);
      return 1;
    }
  }
  row = wpe_listsel_insert(fw->df, fw->nf, ftmp);
  if (row < 0)
  {
    FREE(ftmp);
    return -1;
  }
  fw->nf = row + 1;
  if (fw->nf - fw->ia >= fw->ye - fw->ya)
    fw->ia = fw->nf + fw->ya - fw->ye + 1;
  /* Persist immediately (before the notification, which is modal) so the
     on-disk .prj never drifts from the project window (#137: save on each
     Add, not only on window close). */
  if (e_prj_persist(f) != 0)
  {
    /* The box that said why the file refused is the whole answer; "Added
       to project" would contradict it.  The entry stays in the window. */
    FREE(ftmp);
    return -1;
  }
  if (e_prj_file_there(ftmp) == 0)   /* he may mean to write it, or have typed it wrong */
    WPE_FMT_SHOWN(msg, "Added to project, not on disk yet: %s", ftmp);
  else
    WPE_FMT_SHOWN(msg, "Added to project: %s", ftmp);
  e_message(0, msg, f);
  FREE(ftmp);   /* the list holds its own copy */
  return 0;
}

/**
 * e_prj_add_named - Add the files the manager's Name field names.
 * @fw: the project's list; @named: the text, freed here; @f: the manager.
 *
 * What the user gets: "b.c c.c" typed there adds both, unless one file has
 * that whole name.  One that is in the project already is said, and the ones
 * behind it are added.
 */
static void e_prj_add_named(FLWND *fw, char *named, FENSTER *f)
{
  struct dirfile *files = named ? e_prj_typed_files(named) : NULL;
  char *one;
  int k;

  FREE(named);
  for (k = 0; files && k < files->anz; k++)
    if ((one = WpeStrdup(files->name[k])) == NULL || e_prj_add_file_unique(fw, one, f) < 0)
      break;
  if (files)
    freedf(files);
}

/**
 * WpeFileNameTake - Keep the name of the file picked in the manager.
 * @f: the manager's window; @filen: a buffer of WPE_NAME_SIZE bytes;
 * @name: the picked entry or typed name.
 *
 * A name the file system gave (readdir) is at most WPE_NAME_MAX bytes, so it
 * always fits and a file with a long name can be opened, copied or added to a
 * project like any other.  A name that does not fit is never cut (a cut name
 * is another file): the user is told and the buffer is left empty.
 */
static void WpeFileNameTake(FENSTER *f, char *filen, const char *name)
{
  char msg[WPE_PATH_MSG_MAX];

  if(wpe_path_copy(filen, WPE_NAME_SIZE, name) == 0)
    return;
  wpe_path_say_name_too_long(msg, sizeof msg, "file name");
  e_error(msg, 0, f->fb);
}

/**
 * e_is_list_close_key - Is @c the key that closes a file manager list?
 * @f: the list's window.
 *
 * The key is the one the editor's key style gives the lists, so a user of
 * either style closes a Window list, a project list or the project add
 * manager with the key the bottom bar names.
 */
static int e_is_list_close_key(FENSTER *f, int c)
{
  return(wpe_binding_action(c, wpe_binding_style(f->ed->edopt), WPE_CTX_LIST)
         == WPE_ACT_CLOSE_LIST);
}

/**
 * e_list_close_key - The key code that closes a file manager list, as if
 * it had been pressed.
 * @f: the list's window.
 */
static int e_list_close_key(FENSTER *f)
{
  return(wpe_binding_first_code(WPE_ACT_CLOSE_LIST,
                                wpe_binding_style(f->ed->edopt), WPE_CTX_LIST));
}

/**
 * WpeProjectPathOf - The path of the project picked or named in the manager.
 * @f: the manager's window; @out/@n: receive it; @name: what the Name field
 * holds, a full path or a name in the window's folder.
 *
 * Open Project reads and New Project writes this path, so it is whole or it
 * is refused: a cut path would open "not found" or write a project into a
 * folder the user never named.  The refusal is said here, once.
 * Return: 0, or -1 when the path does not fit.
 */
static int WpeProjectPathOf(FENSTER *f, char *out, size_t n, const char *name)
{
  char msg[WPE_PATH_MSG_MAX];
  int  refused;

  if(name[0] == DIRC)
    refused = wpe_path_copy(out, n, name);
  else
    refused = wpe_path_join(out, n, f->dirct, name);
  if(refused == 0)
    return(0);
  wpe_path_say_too_long(msg, sizeof msg, "project");
  e_error(msg, 0, f->fb);
  return(-1);
}

/**
 * WpeTargetNameNew - The name Move, Copy and Link offer for the user to edit.
 * @f: the file manager's window; @name: the picked file or folder.
 *
 * The user types the new name over the old one, so the field holds the whole
 * name (it never starts as a prefix that Enter would then rename the file
 * to) and has room for a path such as "../x.c".  The buffer is a path's size
 * because the field takes WPE_PATH_FIELD_MAX bytes.
 * Return: the buffer, to FREE; NULL when there is no memory or the name does
 * not fit (the user is told).
 */
static char *WpeTargetNameNew(FENSTER *f, const char *name)
{
  char msg[WPE_PATH_MSG_MAX];
  char *buf = MALLOC(WPE_PATH_SIZE);

  if(buf == NULL)
  {
    e_error(e_msg[ERR_LOWMEM], 0, f->fb);
    return(NULL);
  }
  if(wpe_path_copy(buf, WPE_PATH_SIZE, name) == 0)
    return(buf);
  FREE(buf);
  wpe_path_say_too_long(msg, sizeof msg, "file name");
  e_error(msg, 0, f->fb);
  return(NULL);
}

/**
 * e_say_nul_read - Say on the status row that a file read into the text
 * (Block > Read) lost NUL bytes, when it did.
 * @f: the window the file went into; @info: what the read found.
 *
 * The inserted text is the file without them, so the user knows the bytes
 * are not in the window.  The file on disk is not touched.
 */
static void e_say_nul_read(FENSTER *f, const WpeEolInfo *info)
{
  char line[E_NUL_SAY_MAX];

  if (info->nul <= 0)
    return;
  e_eol_nul_sentence(info->nul, line, sizeof line);
  e_status_say_until_key(f, line);
}

#ifdef DEBUGGER
/** WpeSaveAsTellMarks - The window has a new name: its breakpoints are listed for that file too. */
static void WpeSaveAsTellMarks(FENSTER *fe, char *old_dir, char *old_name)
{
  char *old_path = e_mkfilename(old_dir, old_name);

  if(old_path == NULL)
    return;
  e_d_brk_window_renamed(fe, old_path);
  FREE(old_path);
}
#endif

/**
 * WpeSaveAsSettleName - After Save As tried to write the file under its new
 * name, keep the new name only when the file was written.
 * @fe: the window; @old_dir, @old_name: its name before (taken over here);
 * @saved: the status the write returned.
 *
 * Answering No to the question before the write, or a write that fails,
 * leaves the window under the name it had, so its next Save does not go to a
 * file the user never wrote.
 */
static void WpeSaveAsSettleName(FENSTER *fe, char *old_dir, char *old_name, int saved)
{
  if(saved == WPE_WRITE_WRITTEN)
  {
    /* a window that shared the old name, or shares the new one, has another
       title now */
    e_win_twin_titles_redraw(fe, old_name);
    e_win_twin_titles_redraw(fe, e_window_file_name(fe));
#ifdef DEBUGGER
    WpeSaveAsTellMarks(fe, old_dir, old_name);
#endif
    FREE(old_dir);
    FREE(old_name);
    return;
  }
  FREE(fe->dirct);
  FREE(fe->datnam);
  fe->dirct = old_dir;
  fe->datnam = old_name;
}

/**
 * e_fm_tree_subdir - The subdirectory highlighted in the file manager's tree.
 * @b: the file manager's buffer.
 *
 * Move, Copy, Remove and the drag of a folder act on the highlighted
 * subdirectory; on one of the ancestor rows above them there is nothing to
 * act on, and none of them may start.
 *
 * Return: the subdirectory's name, or NULL for an ancestor row.
 */
char *e_fm_tree_subdir(const FLBFFR *b)
{
  return(wpe_listsel_tree_subdir(b->cd, b->dd, b->dw->nf));
}

/**
 * WpeWriteRangeToFile - Write a part of a window's text to the file the user named.
 * @fe: the window; @from, @to: the part; @filen: the name typed in the file manager.
 *
 * The window keeps its own name and its text.  A write that fails says why
 * and where, so the user knows the file is not there.
 * Return: 1 when the file holds the part, else 0.
 */
static int WpeWriteRangeToFile(FENSTER *fe, POINT from, POINT to, const char *filen)
{
  WpeWriteOutcome  o;
  char            *dir = NULL, *name = NULL, *path;
  int              written;

  WpeFilenameToPathFile((char *)filen, &dir, &name);
  path = (dir && name) ? e_mkfilename(dir, name) : NULL;
  FREE(dir);
  FREE(name);
  if(path == NULL)
    return(0);
  written = wpe_write_range(fe, path, from.x, from.y, to.x, to.y, 1, &o) == 0;
  if(!written)
    wpe_write_say(fe, &o, WPE_WRITE_THEN_KEPT);
  FREE(path);
  return(written);
}

/** WpeSaveAsIsCopy - Does Save As leave @fe as it is and write a copy?  A window nobody types in: Messages,
    a file closed to writing, a page of the editor's own. */
static int WpeSaveAsIsCopy(const FLBFFR *b, const FENSTER *fe)
{
  return(b->sw == 4 && fe->ins == WPE_INS_READONLY);
}

/**
 * WpeSaveAsCopy - Write the whole text of a read-only window under @filen.
 *
 * The user gets the file he named, say the output of a build; the window goes on as what it was, and
 * the status row says the copy is there.
 * Return: 1 when it was written; else a box said why.
 */
static int WpeSaveAsCopy(FENSTER *fe, const char *filen)
{
  POINT from = { 0, 0 }, to;

  to.x = E_BUFFER_ROW_END(e_window_text(fe));
  to.y = e_window_text(fe)->mxlines - 1;
  return(WpeWriteRangeToFile(fe, from, to, filen));
}

/** WpeSaveAsCopySay - Say on the status row that the copy of @fe is in @filen. */
static void WpeSaveAsCopySay(FENSTER *fe, const char *filen)
{
  char        say[WPE_NAME_SIZE + sizeof "saved a copy: "];
  const char *name = strrchr(filen, DIRC);

  WPE_FMT_SHOWN(say, "saved a copy: %s", name ? name + 1 : filen);
  e_status_say(fe, say);
}

/** WpeSaveUnderName - Save As of a window the user edits: the file is written and the window takes its name. */
static void WpeSaveUnderName(FENSTER *fe, char *filen)
{
  char *folder = fe->dirct, *title = e_window_title_detach(fe);   /* kept until the file is written */

  WpeFilenameToPathFile(filen, &fe->dirct, &fe->datnam);
  WpeSaveAsSettleName(fe, folder, title, wpe_write_save(fe, WPE_WRITE_THEN_NAME_KEPT, title));
}

/**
 * WpeWriteAsAsked - Write what the open box is for: the block, a copy, or the window under its new name.
 * @b: the box; @fe: the window; @se: its screen, with the marks; @filen: the name typed.
 * Return: 1 when a copy of a read-only window was written, which the status row then says.
 */
static int WpeWriteAsAsked(const FLBFFR *b, FENSTER *fe, SCHIRM *se, char *filen)
{
  if(b->sw != 4)
  {
    (void)WpeWriteRangeToFile(fe, se->mark_begin, se->mark_end, filen);
    return(0);
  }
  if(WpeSaveAsIsCopy(b, fe))
    return(WpeSaveAsCopy(fe, filen));
  WpeSaveUnderName(fe, filen);
  return(0);
}

/* File Manager Handler */
/* The noun of a refusal when the File Manager lists a folder. */
#define FM_FOLDER_WHAT "folder"

/* The noun of a refusal when the text of a file is read into the window. */
#define FM_BLOCK_SOURCE_WHAT "file"

/**
 * fm_open_block_source - Open the file the File Manager reads into a window.
 * @name: the file the user picked; @o: receives why it was refused.
 *
 * A name that holds a pipe or a terminal is refused and named, so reading a
 * file into the text never waits for a writer.  The user asked for this
 * file, so its size is not limited.
 * Return: the open stream (fclose it), or NULL.
 */
static FILE *fm_open_block_source(const char *name, WpeReadOutcome *o)
{
  WpeReadAsk ask = WPE_READ_ASK_LOAD(FM_BLOCK_SOURCE_WHAT);

  return(wpe_read_stream_open(name, &ask, o));
}

/* The manager's mode that adds files to a project (b->sw). */
#define FM_MODE_ADD 5

/**
 * fm_left_behind - The File Manager's window is no longer the one in front.
 * @cn: the editor's windows; @f: the manager's window, which may be gone;
 * @sw: the manager's mode, kept at entry; @svdir: the folder saved at entry
 * or NULL, freed here.
 *
 * Work that needs no text window (a notice, what follows a build) can end the
 * window the manager holds or put another in front while it waits for a key.
 * The manager then leaves as it does when the user switches windows: the
 * folder it saved comes back, and the add manager closes.  Nothing of the
 * window is read.
 * Return: 0, the manager's answer for a window left.
 */
static int fm_left_behind(ECNT *cn, FENSTER *f, int sw, char *svdir)
{
  char *dirtmp;

  if(svdir != NULL)
  {
    fm_change_folder(cn, NULL, svdir);
    dirtmp = WpeGetCurrentDir(cn);
    FREE(cn->dirct);
    cn->dirct = dirtmp;
    FREE(svdir);
  }
  if(sw == FM_MODE_ADD)
    (void)e_window_close(f);
  return(0);
}

/* What the work is called while a typed name is looked at. */
#define FM_TYPED_WHAT "Name"

/**
 * fm_typed_answers_above - Does the folder the typed @name lies in answer?  The manager's own has been asked.
 */
static int fm_typed_answers_above(const char *name)
{
  char  above[WPE_PATH_SIZE];
  char *slash;

  if(wpe_path_copy(above, sizeof above, name) != 0 || (slash = strrchr(above, DIRC)) == NULL || slash == above)
    return(1);
  *slash = '\0';
  return(wpe_far_answers_asked(above, WPE_FAR_ANSWER_MS));
}

/**
 * fm_typed_is_folder - Is the name typed in the Name field a folder?
 *
 * What the user gets: the editor never goes to sleep on a dead mount here.  A name that gives no answer in
 * a folder that does is the mount itself, a folder, and entering it says so; a name behind a dead mount is
 * left to the change into its folder, which names the mount.
 */
static int fm_typed_is_folder(FENSTER *f, const char *name)
{
  WpeWork     work;
  struct stat st;
  int         answers, is_mount;

  if(name[0] == '\0')
    return(0);
  e_work_begin(&work, FM_TYPED_WHAT, WPE_WORK_DROPS_KEYS);
  answers = wpe_far_answers_asked(name, WPE_FAR_ANSWER_MS);
  is_mount = !answers && fm_typed_answers_above(name);
  if(fm_look_ends(f, &work))
    return(0);
  if(!answers)
    return(is_mount);
  return(fm_look_first(f, FM_TYPED_WHAT, name, 1, &st) == 0 && S_ISDIR(st.st_mode));
}

/** fm_key_of_return - The manager's own key in this mode: what Return in the Name field does. */
static int fm_key_of_return(const FLBFFR *b)
{
  switch(b->sw)
  {
    case 1:           return(AltR);
    case 2:           return(AltW);
    case 4:           return(AltS);
    case FM_MODE_ADD: return(AltA);
    default:          return(AltE);
  }
}

/**
 * fm_typed_folder_end - Where the folder ends in what the user typed in the Name field.
 * @f/@b: the manager; @c: the key the field ended with.
 *
 * What the user gets: a folder typed with Return, or with the key of the same button, is entered and its
 * files are listed, as in every file dialog.  Such a name is given the list's mask behind it, so it goes
 * the way a typed "folder/mask" goes.
 * Return: the place of the last slash in the field, or -1 when what was typed names no folder.
 */
static int fm_typed_folder_end(FENSTER *f, FLBFFR *b, int c)
{
  const char *mask = b->sw == 0 && b->prj_sel != FM_PRJ_NONE ? "*.prj" : SUDIR;
  char  listed[WPE_PATH_SIZE];
  int   i;

  if((c == WPE_CR || c == fm_key_of_return(b)) && fm_typed_is_folder(f, b->rdfile) &&
     wpe_path_join(listed, sizeof listed, b->rdfile, mask) == 0)
    memcpy(b->rdfile, listed, strlen(listed) + 1);
  for(i = strlen(b->rdfile); i >= 0 && b->rdfile[i] != DIRC; i--)
    ;
  return(i);
}

/**
 * fm_key_after_folder - What a name typed with its folder goes on with, once the folder is entered.
 * @b: the manager, the name alone in its field; @typed: the key that ended the field.
 *
 * What the user gets: one Return on "src/main.c" opens it, and in Save As it saves there, as in every file
 * dialog.  A mask only lists.
 * Return: the key, or 0 to stay in the field.
 */
static int fm_key_after_folder(const FLBFFR *b, int typed)
{
  int key = fm_key_of_return(b);

  if((typed != WPE_CR && typed != key) || b->rdfile[0] == '\0' || strpbrk(b->rdfile, "*?[") != NULL)
    return(0);
  return(key);
}

/** fm_lies_in - Is the folder @dir, followed to its place, the folder @root (a real path) or one below it? */
static int fm_lies_in(const char *root, const char *dir)
{
  char   real[WPE_PATH_SIZE];
  size_t len = strlen(root);

  return(realpath(dir, real) != NULL && strncmp(real, root, len) == 0 && (real[len] == '\0' || real[len] == DIRC));
}

/**
 * fm_link_in_basket - The first soft link of the wastebasket that the way to a folder goes through.
 * @basket: the wastebasket; @dir: the folder, as typed or chosen; @link/@n: receive the way down to the link.
 *
 * A link above the wastebasket (a home that is one) is none of its own.  No link of the wastebasket is followed.
 * Return: 1 with the link in @link, 0 when there is none, -1 with errno when a part of the way cannot be looked at.
 */
static int fm_link_in_basket(const char *basket, const char *dir, char *link, size_t n)
{
  char        root[WPE_PATH_SIZE], above[WPE_PATH_SIZE];
  const char *start = dir[0] == DIRC ? DIRS : ".";
  const char *end = dir;
  struct stat st;

  if(realpath(basket, root) == NULL || wpe_path_copy(above, sizeof above, start) != 0)
    return(-1);
  while(*(end += strspn(end, DIRS)) != '\0')
  {
    end += strcspn(end, DIRS);
    if(wpe_path_copy(link, n, dir) != 0)
      return(-1);
    link[end - dir] = '\0';
    if(lstat(link, &st) != 0)
      return(-1);
    if(S_ISLNK(st.st_mode) && fm_lies_in(root, above))
      return(1);
    if(wpe_path_copy(above, sizeof above, link) != 0)
      return(-1);
  }
  return(0);
}

/**
 * fm_basket_keeps - Does the wastebasket's window stay where it is instead of entering a folder?
 * @cn: the desktop; @f: the window; @dir: the folder.
 *
 * What the user gets: a removed link that leads to one of his folders does not take him there while he
 * believes he is among the removed files, however the way through it is written.  The box names the link.
 * A folder that gives no answer is left to fm_change_folder, which says so.
 */
static int fm_basket_keeps(ECNT *cn, FENSTER *f, const char *dir)
{
  char        link[WPE_PATH_SIZE], text[WPE_PATH_SIZE + 128];
  const char *slash, *name;
  char       *basket;
  int         found;

  if(!wpe_far_answers_asked(dir, WPE_FAR_ANSWER_MS) || (basket = WpeWastebasketDir(cn)) == NULL)
    return(0);
  found = fm_link_in_basket(basket, dir, link, sizeof link);
  if(found < 0)
    e_say_path_refused(f, "folder", dir, errno);
  FREE(basket);
  if(found > 0)
  {
    slash = strrchr(link, DIRC);           /* its name alone, so that a long way to it never cuts the reason */
    name = slash != NULL ? slash + 1 : link;
    (void)wpe_path_say_refused_because(text, sizeof text, "folder", name, "it is a link out of the wastebasket");
    e_error(text, 0, f->fb);
  }
  return(found != 0);
}

int WpeHandleFileManager(ECNT * cn)
{
  FENSTER        *f = cn->f[cn->mxedt], *fe = NULL;
  WpeEolInfo      read_info;
  WpeReadOutcome  read_out;
  FLBFFR         *b = e_window_files(f);
  int             sw;                 /* b->sw, kept: b may be gone when a read returns */
  BUFFER         *be = NULL;
  SCHIRM         *se = NULL;
  int             c = AltC, i, j;
  int             copied = 0;      /* a read-only window's text went into the named file */
  char           *subdir;          /* the directory tree's selected subdirectory */
  int             winnum = 0, nco, fmode, len;
  POINT           mark_end;
  int             g[4], cold = AltN;
  int             goes_on = 0;     /* the key a name typed with its folder waits for, 0: none */
  char            filen[WPE_NAME_SIZE], *ftmp, *svdir = NULL;
  char           *dirtmp = NULL;
  PIC            *outp = NULL;
  FILE           *fp;
  struct stat     buf;
  int             open_prj = 0;      /* 1 = open selected .prj after FM closes */
  int             new_prj = 0;        /* 1 = create (New Project) vs open existing */
  char            prj_path[WPE_PATH_SIZE];

  /* check whether we really get a file-manager window here */
  if(f->dtmd != DTMD_FILEMANAGER)
    return(0);
  sw = b->sw;
  svdir = fm_folder_to_return_to(cn, f, b);

  nco = b->cd->anz - 1;
  /* when searching among files, search hidden ones as well */
  fmode = wpe_fm_flopt(f) & FM_SHOW_HIDDEN_FILES ? 1 : 0;
  /* in execution mode show hidden dirs as well */
  if(b->sw == 3)
    fmode |= 2;

  /* searching for the last edited/touched file on the desktop */
  for(i = cn->mxedt; i > 0; i--)
  {
    if (DTMD_ISTEXT(cn->f[i]->dtmd))
    {
      fe = cn->f[i];
      be = e_window_text(fe);
      se = e_window_screen(fe);
      winnum = cn->edt[i];
      break;
    }
  }
  strcpy(f->fd.file, b->rdfile);

  /* go until quit */
  while(c != WPE_ESC)
  {
    fm_show_lists(f, b, c);                    /* the dir tree and the file list */

    switch(c = fm_heed_silent_folder(cn, f, c, &cold))
    {
      /* filename entry box activation */
      case AltN:
        cold = c;
        fk_cursor(1);
        /* get some answer from the name entry box, 
           result file copied into b->rdfile */
        c = e_schr_lst_wsv(b->rdfile, f->a.x + b->xfa, e_fm_field_row(f), b->xfd + 1, WPE_PATH_FIELD_MAX,
                               f->fb->fr.fb, f->fb->fz.fb, &f->ed->fdf, f, &b->name_mem);
        if(c == WPE_TOP_CHANGED)
          return(fm_left_behind(cn, f, sw, svdir));

        /* determine the entered filename, going backward */
        i = fm_typed_folder_end(f, b, c);
        strcpy(f->fd.file, b->rdfile + 1 + i);

        /* there is some directory structure in the filename */
        if(i >= 0)
        {
          if(i == 0)
            i++;
          b->rdfile[i] = '\0';
          /* change the working directory */
          FREE(f->dirct);
          if((f->dirct = MALLOC(strlen(b->rdfile) + 1)) == NULL)
            e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
          strcpy(f->dirct, b->rdfile);

          /* restore original filename */
          strcpy(b->rdfile, f->fd.file);
          goes_on = fm_key_after_folder(b, c);
          c = AltC;
        }
#if  MOUSE
        /* if mouse was used (the reason it returned) get appropriate key interpretation */
        if(c == -1)
          c = WpeMngMouseInFileManager(f);
#endif
        if(wpe_binding_window_number(c) != 0)
        {
          /* window changing, make the entry unhighlighted */
          e_schr_nchar_wsv(b->rdfile, f->a.x + b->xfa, e_fm_field_row(f), 0, b->xfd + 1,
                           f->fb->fr.fb, f->fb->fz.fb);
          break;
        }
        if(c == CLE || c == CCLE) /* goto dir name window */
          c = AltD;
        else if(c == CDO || c == BDO || c == WPE_TAB) /* goto file list window */
          c = AltF;
        else if(c == WPE_BTAB) /* goto dir tree window */
          c = AltT;
        else if(    (   c == WPE_CR 
                     || (b->sw == 0 && c == AltE)
                     || (b->sw == 1 && c == AltR) 
                     || (b->sw == 2 && c == AltW) 
                     || (b->sw == 3 && c == AltE) 
                     || (b->sw == 5 && c == AltA) 
                     || (b->sw == 4 && (c == AltS || c == AltY)) ) 
                 && (   strstr(b->rdfile, "*") 
                     || strstr(b->rdfile, "?")
                     || strstr(b->rdfile, "[") ) )
        {
          WpeMouseChangeShape(WpeWorkingShape);
          /* free up existing structures */
          freedf(b->df);
          freedf(b->fw->df);
          /* find files according to the new pattern and set up the drawing */
          WpeFileListFill(&b->df, b->fw, b->rdfile, fmode, wpe_fm_flopt(f) >> 9, cn);
          b->fw->ia = b->fw->nf = 0;
          b->fw->ja = b->fw->srcha;
          /* jump to file list window */
          c = AltF;
          WpeMouseRestoreShape();
        }
        else
        {
          WpeFileNameTake(f, filen, b->rdfile);
          if(c == WPE_CR)
            c = fm_key_of_return(b);
        }
        /* entry window is left, make the entry unhighlighted */
        if(c != AltN)
          e_schr_nchar_wsv(b->rdfile, f->a.x + b->xfa, e_fm_field_row(f), 0, b->xfd + 1,
                           f->fb->fr.fb, f->fb->fz.fb);
        fk_cursor(0);
        break;

      /* directory name entry box activation */
      case AltD:
        cold = c;
        fk_cursor(1);

        /* get the directory name */
        /* The field takes WPE_PATH_FIELD_MAX bytes and its buffer holds one
           more for the terminator; a window's folder always fits. */
        if ((dirtmp = WpeMalloc(WPE_PATH_SIZE)) == NULL)        /* dirct mat not have enough memory */
          e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

        if (wpe_path_copy(dirtmp, WPE_PATH_SIZE, f->dirct) != 0)
          dirtmp[0] = '\0';

        c = e_schr_lst_wsv(dirtmp, f->a.x + b->xda, e_fm_field_row(f), b->xdd + 1, WPE_PATH_FIELD_MAX,
                               f->fb->fr.fb, f->fb->fz.fb, &f->ed->ddf, f, &b->dir_mem);
        if(c == WPE_TOP_CHANGED)
        {
          WpeFree(dirtmp);
          return(fm_left_behind(cn, f, sw, svdir));
        }
        FREE(f->dirct);
        f->dirct = WpeStrdup(dirtmp);
        WpeFree(dirtmp);

#if  MOUSE
        if(c == -1)
          c = WpeMngMouseInFileManager(f);
#endif
        if(c == CRI || c == CCRI) /* goto name entry windwow */
          c = AltN;
        else if(c == CDO || c == BDO || c == WPE_TAB) /* goto dir tree window */
          c = AltT;
        else if(c == WPE_BTAB) /* goto file list window */
          c = AltF;
        else if(c == WPE_CR) /* change dir */
          c = AltC;
        /* window left, make the entry unhighlighted */
        if(c != AltD)
          e_schr_nchar_wsv(f->dirct, f->a.x + b->xda, e_fm_field_row(f), 0, b->xdd + 1,
                           f->fb->fr.fb, f->fb->fz.fb);
        fk_cursor(0);
        break;

      /* directory tree list window activation */
      case AltT:
        cold = c;
        c = e_file_window(1, b->dw, f->fb->ft.fb, f->fb->fz.fb);
        if(c == WPE_TOP_CHANGED)
          return(fm_left_behind(cn, f, sw, svdir));
#if  MOUSE
        if(c == MBKEY)         /* handle mouse actions in the window */
          c = WpeMngMouseInFileManager(f);
        else if(c < 0)
          c = WpeMouseInFileDirList(c, 1, f);
#endif
        if(c == CCRI)
          c = AltF;
        else if(c == BUP)
          c = AltD;
        else if(c == WPE_TAB)
          c = AltN;
        else if(c == WPE_BTAB)
          c = AltD;
        else if(c == AltC || (c == WPE_CR && b->dw->nf != nco))
        {
          if ((dirtmp = WpeAssemblePath(f->dirct, b->cd, b->dd, b->dw->nf, f)))
          {
            FREE(f->dirct);
            f->dirct = dirtmp;
            e_schr_nchar_wsv(f->dirct, f->a.x + b->xda, e_fm_field_row(f), 0, b->xdd + 1,
                             f->fb->fr.fb, f->fb->fz.fb);
            f->ed->ddf = e_add_df(f->dirct, f->ed->ddf);
            c = AltC;
          }
          /* there is only one case when it cannot assemble the path,
             that it cannot access wastebasket, then quit the file manager */
          else
            c = WPE_ESC;
        }
        else if(c == WPE_CR)
          c = AltT;
        break;

      /* file list window activation */
      case AltF:
        if(b->df->anz < 1)
        {
          c = cold;
          if(c == AltF || b->one_list)   /* an empty list takes no keys: its field does, and shows it */
            c = AltN;
          break;
        }
        cold = c;
        c = e_file_window(1, b->fw, f->fb->ft.fb, f->fb->fz.fb);
        if(c == WPE_TOP_CHANGED)
          return(fm_left_behind(cn, f, sw, svdir));
#if  MOUSE
        if(c == MBKEY)
          c = WpeMngMouseInFileManager(f);
        else if(c < 0)
          c = WpeMouseInFileDirList(c, 0, f);
#endif
        if(c == BUP)  /* goto file name entry window */
          c = AltN;
        else if(c == CCLE) /* goto dir tree window */
          c = AltT;
        else if(c == WPE_TAB) /* goto dir entry window */
          c = AltD;
        else if(c == WPE_BTAB) /* goto file name entry window */
          c = AltN;
        else if(c == WPE_CR)  /* action selected */
        {
          if(b->sw == 1)
            c = AltR;
          else if(b->sw == 2)
            c = AltW;
          else if(b->sw == 4)
            c = AltS;
          else if(b->sw == 5)
            c = AltA;
          else
            c = AltE;
        }
        if(   (b->sw == 1 && c == AltR)  /* in case of action store the filename */
           || (b->sw == 2 && c == AltW)
           || (b->sw == 3 && c == AltE)
           || (b->sw == 0 && c == AltE) 
           || (b->sw == 4 && (c == AltS || c == AltY)) )
        {
          WpeFileNameTake(f, filen, *(b->df->name + b->fw->nf));
        }
        break;

      /* change dir button activation */
      case AltC:
        c = cold;
        j = goes_on;
        goes_on = 0;
        /* if the current dir is equal to the "newly" entered dir, break */
        if(!strcmp(f->ed->dirct, f->dirct))
        {
          if(j != 0)
            c = j;
          break;
        }

        if((b->sw == 0) && (f->save == 1) && fm_basket_keeps(cn, f, f->dirct))
        {
          FREE(f->dirct);
          f->dirct = WpeStrdup(f->ed->dirct);
          break;
        }

        /* change to the desired dir with system error checking */
        if(fm_change_folder(cn, f, f->dirct) && j != 0)
          c = j;

        /* get current directory */
        dirtmp = WpeGetCurrentDir(f->ed);

        /* change the shape of the mouse */
        WpeMouseChangeShape(WpeWorkingShape);

        FREE(f->dirct);
        f->dirct = dirtmp;

        /* free up all relevant structures */
        freedf(b->df);
        freedf(b->fw->df);
        freedf(b->cd);
        freedf(b->dw->df);
        freedf(b->dd);

        /* reset the current dir path in the control structure */
        if((f->ed->dirct = REALLOC(f->ed->dirct, strlen(f->dirct) + 1)) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, f->fb);
        else
          strcpy(f->ed->dirct, f->dirct);

        /* setup current directory structure */
        b->cd = WpeCreateWorkingDirTree(f->save, cn);
        /* find all other directories in the current dir */
        b->dd = WpeFolderTreeRead(f, b, SUDIR);
        /* setup the drawing in the dir tree window */
        b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);

        nco = fm_tree_to_current(b);

        /* finds all files matching the pattern and sets up the drawing */
        WpeFileListFill(&b->df, b->fw, b->rdfile, fmode, wpe_fm_flopt(f) >> 9, cn);
        b->fw->nf = b->fw->ia = 0;
        b->fw->ja = 12;

        /* change the shape of the mouse back */
        WpeMouseRestoreShape();
        break;

      /* link file activation */
      case AltL:
      /* copy file activation */
      case AltO:
      /* move file activation */
      case AltM:
        /* moving/copying a file is valid only in mode 0 (open/new file) */
        if(b->sw != 0)
        {
          c = cold;
          break;
        }
        j = c;

        /* we are coming from files */
        if(cold == AltF)
        {
          if((ftmp = WpeTargetNameNew(f, *(b->df->name + b->fw->nf))) == NULL)
          {
            c = cold;
            cold = AltN;
            break;
          }

          /* make the file name editable */
          c = e_schreib_leiste(ftmp, b->fw->xa, b->fw->ya + b->fw->nf - b->fw->ia,
                               b->fw->xe - b->fw->xa, WPE_PATH_FIELD_MAX, f->fb->fr.fb, f->fb->fz.fb);
          if(c == WPE_TOP_CHANGED)
          {
            FREE(ftmp);
            return(fm_left_behind(cn, f, sw, svdir));
          }
          if(c == WPE_CR)
          {
            if(j == AltM)
              e_rename(*(b->df->name + b->fw->nf), ftmp, f); /* move */
            else if(j == AltL)
              e_link(*(b->df->name + b->fw->nf), ftmp, f); /* link */
            else if(j == AltO)
              e_copy(*(b->df->name + b->fw->nf), ftmp, f); /* copy */

            /* after copying/moving/linking, free up the old structures */
            freedf(b->df);
            freedf(b->fw->df);

            /* generate the new file list and set up the drawing of it */
            WpeFileListFill(&b->df, b->fw, b->rdfile, fmode, wpe_fm_flopt(f) >> 9, cn);
            b->fw->ia = b->fw->nf = 0;
            b->fw->ja = b->fw->srcha;
          }
          FREE(ftmp);
        }
        /* we are coming from dirs */
        else if(cold == AltT && (subdir = e_fm_tree_subdir(b)) != NULL)
        {
          /* selected dir: subdir */
          if((ftmp = WpeTargetNameNew(f, subdir)) == NULL)
          {
            c = cold;
            cold = AltN;
            break;
          }

          /* separate the dir name from other drawings in the line */
          for(i = 0; *(b->dw->df->name[b->dw->nf] + i) &&
              (*(b->dw->df->name[b->dw->nf] + i) <= 32 ||
               *(b->dw->df->name[b->dw->nf] + i) >= 127); i++)
            ;

          if(!WpeIsXwin())
            i += 3;
          b->dw->ja = i;
          e_pr_file_window(b->dw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
          /* make the name editable */
          c = e_schreib_leiste(ftmp, b->dw->xa, b->dw->ya + b->dw->nf - b->dw->ia,
                               b->dw->xe - b->dw->xa, WPE_PATH_FIELD_MAX, f->fb->fr.fb, f->fb->fz.fb);
          if(c == WPE_TOP_CHANGED)
          {
            FREE(ftmp);
            return(fm_left_behind(cn, f, sw, svdir));
          }
          if(c == WPE_CR)
          {
            if(j == AltM)
              e_rename(subdir, ftmp, f); /* move */
            else if(j == AltL)
              e_link(subdir, ftmp, f); /* link */
            else if(j == AltO)
              e_copy(subdir, ftmp, f); /* copy */

            /* free up structures */
            freedf(b->cd);
            freedf(b->dw->df);
            freedf(b->dd);

            /* determine current directory */
            b->cd = WpeCreateWorkingDirTree(f->save, cn);
            /* find all other directories in the current */
            b->dd = WpeFolderTreeRead(f, b, SUDIR);
            /* setup drawing */
            b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);
            nco = fm_tree_to_current(b);
          }
          FREE(ftmp);
        }
        c = cold;
        cold = AltN; /* go back to name entry */
        break;

      /* remove button activation */
      case ENTF:
        if(b->sw != 0)
        {
          c = cold;
          break;
        }
      /* remove button activation */
      case AltR:
        if(b->sw == 0)
        {
          /* coming from file list */
          if(cold == AltF)
          {
            WpeRemove(*(b->df->name + b->fw->nf), f); /* remove the file */

            /* free up structures */
            freedf(b->df);
            freedf(b->fw->df);

            /* find files according to the pattern and set up the drawing */
            WpeFileListFill(&b->df, b->fw, b->rdfile, fmode, wpe_fm_flopt(f) >> 9, cn);
            b->fw->ia = b->fw->nf = 0;
            b->fw->ja = b->fw->srcha;
          }
          /* coming from the dir tree list and the selected dir is a subdir of
             the current directory */
          else if(cold == AltT && (subdir = e_fm_tree_subdir(b)) != NULL)
          {
            WpeRemove(subdir, f);  /* remove the dir */

            /* free up structures */
            freedf(b->cd);
            freedf(b->dw->df);
            freedf(b->dd);

            /* determine current directory */
            b->cd = WpeCreateWorkingDirTree(f->save, cn);
            /* find all other directories in the current */
            b->dd = WpeFolderTreeRead(f, b, SUDIR);
            /* setup drawing */
            b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);
            nco = fm_tree_to_current(b);
          }
          c = cold;
          cold = AltN; /* go back to name entry */
          break;
        }

      /* edit/execute button activation */
      case AltE:
        if(   (c == AltE && b->sw != 0 && b->sw != 3) 
           || (c == AltR && b->sw != 1) )
        {
          c = cold;
          break;
        }
        if(b->sw == 3) /* file-manager in execution mode */
        {
          if(cold == AltF)
            WpeFileNameTake(f, filen, *(b->df->name + b->fw->nf));
          if(!WpeIsXwin())
          {
            outp = wpe_box_command_view(f->fb->ws);
            fk_locate(0, 0);
            fk_cursor(1);
#if  MOUSE
            g[0] = 2;
            fk_mouse(g);
#endif
            e_sys_ini();
            printf(e_msg[ERR_EXEC], filen);
            fflush(stdout);
          }
          if (e_execute_file(filen))
          {
            if(!WpeIsXwin())
              e_sys_end();
            e_error(e_msg[ERR_COMMAND], 0, f->fb);
          }
          else if(!WpeIsXwin())
          {
            printf("%s", e_msg[ERR_HITCR]);
            fflush(stderr);
            fflush(stdout);
            e_t_wait_for_enter_on_raw_terminal();
          }
          if(!WpeIsXwin())
          {
            e_sys_end();
            e_close_view(outp, 1);
            fk_cursor(0);
#if MOUSE
            g[0] = 1;
            fk_mouse(g);
#endif
          }
          c = cold;
          break;
        }
        else
        {
          /* if there is only a pattern get back to file selection */
          if(strstr(filen, "*") || strstr(filen, "?"))
          {
            c = AltF;
            break;
          }
          /* Open-Project mode: remember the chosen .prj and leave the
             manager; the post-loop close opens it (avoids double close). */
          if(b->prj_sel)
          {
            if(WpeProjectPathOf(f, prj_path, sizeof(prj_path), filen) != 0)
            {
              c = AltN;
              break;
            }
            open_prj = 1;
            new_prj = (b->prj_sel == FM_PRJ_NEW);  /* New vs Open Project */
            c = WPE_ESC;
            break;
          }
          /* there is no open ??? file */
          if(b->sw == 0 || !fe)
          {
            /* close on open request */
            if(wpe_fm_flopt(f) & FM_CLOSE_WINDOW)
            {
              (void)e_window_close(f);
            }
            /* editing the file, or opening it as a project when it is a .prj */
            e_open_named_file(cn, filen);
          }
          else
          {
            /* try to open the file, no success return */
            if((fp = fm_open_block_source(filen, &read_out)) == NULL)
            {
              e_say_read_refused(f, FM_BLOCK_SOURCE_WHAT, filen, &read_out);
              c = cold;
              break;
            }
            if(access(filen, 2) != 0)
              f->ins = WPE_INS_READONLY;
            (void)e_window_close(f);
            e_switch_window(winnum, fe);
            fe = cn->f[cn->mxedt];
            be = e_window_text(fe);
            se = e_window_screen(fe);
            f = cn->f[cn->mxedt];
            /* the buffer's style stands: the file's own is not kept */
            memset(&read_info, 0, sizeof(read_info));
            if(e_read_file_into(fp, be, be->b.x, be->b.y, 0, &read_info, &mark_end) == E_BUFFER_OK)
            {
              /* the inserted text is the block */
              e_buffer_mark_from(be, E_BUFFER_MARK_BEGIN, E_BUFFER_POS_CURSOR);
              e_buffer_mark_set(be, E_BUFFER_MARK_END, mark_end.y, mark_end.x);
            }
            else
            {
              wpe_buffer_say_nomem(be, "the insert");
              read_info.nul = 0;                /* nothing was inserted: nothing to tell */
            }
            fclose(fp);

            e_schirm(fe, 1);
            e_say_nul_read(fe, &read_info);
          }

          /* if there was no error */
          dirtmp = WpeGetCurrentDir(cn);
          FREE(cn->dirct);
          cn->dirct = dirtmp;

          if (svdir != NULL)
          {
            /* go back to the saved directory */
            fm_change_folder(cn, NULL, svdir);

            /* determine current dir */
            dirtmp = WpeGetCurrentDir(cn);

            FREE(cn->dirct);
            cn->dirct = dirtmp;

            FREE(svdir);
            svdir = NULL;
          }

          return(0);
        }

      case AltW: /* write activation */
      case AltS: /* save activation */
        if(   (c == AltW && b->sw != 2) 
           || (c == AltS && b->sw != 4)
           || !fe )
        {
          c = cold;
          break;
        }
        /* only file pattern, return */
        if(strstr(filen, "*") || strstr(filen, "?"))
        {
          c = AltF;
          break;
        }
        /* check whether the file exist */
        if(!access(filen, F_OK))
        {
          i = WpeAskOverwrite(f, b, fe, filen);
          if(i == WPE_ESC)
          {
            c = WPE_ESC;
            break;
          }
          else if(i == 'N')
          {
            c = AltN;            /* back to the name field, which still shows the name asked about */
            break;
          }
        }
        if(WpeSaveAsIsTranscript(b, fe))
          return(WpeSaveAsTranscript(f, fe, filen, &svdir));
        copied = WpeWriteAsAsked(b, fe, se, filen);

        if(b->sw == 4 && !WpeSaveAsIsCopy(b, fe) && (f->ed->edopt & ED_SYNTAX_HIGHLIGHT))
        {
          if(fe->c_sw)
            FREE(fe->c_sw);
          if(WpeIsProg())
            e_add_synt_tl(fe->datnam, fe);
          if(fe->c_st)
          {
            if(fe->c_sw)
              FREE(fe->c_sw);
            fe->c_sw = e_sc_txt(NULL, e_window_text(fe));
          }
          e_rep_win_tree(f->ed);
        }
        if(svdir != NULL)
        {
          /* go back to the saved directory */
          fm_change_folder(cn, NULL, svdir);

          /* determine current dir */
          dirtmp = WpeGetCurrentDir(cn);

          FREE(cn->dirct);
          cn->dirct = dirtmp;

          FREE(svdir);
          svdir = NULL;
        }

        (void)e_window_close(f);
        if(copied)
          WpeSaveAsCopySay(fe, filen);
        return(0);

      /* make dir button activation */
      case EINFG:
      case AltK:
        if(b->sw != 0)
        {
          c = cold;
          break;
        }
        /* create new directory */
        if(WpeMakeNewDir(f) != 0)
        {
          c = cold;
          break;
        }

        /* free up old structures */
        freedf(b->dd);
        freedf(b->dw->df);

        /* create new directory structure */
        b->dd = WpeFolderTreeRead(f, b, SUDIR);
        b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);
        /* go to the line where the new dir is */
        for(i = 0; i < b->dd->anz && strcmp(b->dd->name[i], "new.dir"); i++)
          ;
        /* set the slidebar variables */
        if((b->dw->nf = b->cd->anz + i) >= b->dw->df->anz)
          b->dw->nf = b->cd->anz - 1;
        if(b->dw->nf - b->dw->ia >= b->dw->ye - b->dw->ya)
          b->dw->ia = b->dw->nf + b->dw->ya - b->dw->ye + 1;
        else if(b->dw->nf - b->dw->ia < 0)
          b->dw->ia = b->dw->nf;
        cold = AltT;
        /* let the user modify the newly created dir */
        c = AltM;
        break;

      /* attribute/add file button activation */
      case AltA:
        /* not valid mode */
        if(b->sw != 0 && b->sw != 5)
        {
          c = cold;
          break;
        }
        /* attribute button */
        if(b->sw == 0)
        {
          if(cold == AltF) /* coming from file list */
          {
            WpeFileNameTake(f, filen, *(b->df->name + b->fw->nf));
            /* change the file attributes */
            WpeFileDirAttributes(filen, f);

            /* free up old file list structures */
            freedf(b->df);
            freedf(b->fw->df);

            /* create new file list and set up the drawing */
            WpeFileListFill(&b->df, b->fw, b->rdfile, fmode, wpe_fm_flopt(f) >> 9, cn);
          }
          else if(cold == AltT && (subdir = e_fm_tree_subdir(b)) != NULL) /* coming from dir tree */
          {
            if((ftmp = MALLOC(strlen(subdir) + 1)) == NULL)
              e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

            strcpy(ftmp, subdir);
            /* change the dir attributes */
            WpeFileDirAttributes(ftmp, f);

            FREE(ftmp);

            /* free up old file list structures */
            freedf(b->dd);
            freedf(b->dw->df);
            /* create new dir list */
            b->dd = WpeFolderTreeRead(f, b, SUDIR);
            /* setup drawing */
            b->dw->df = WpeGraphicalDirTree(b->cd, b->dd, cn);
          }
          c = cold;
        }
        else if(b->sw == 5) /* it is in project management */
        {
          FLWND *fw = e_window_list(cn->f[cn->mxedt - 1]);
          if (cold != AltN)
            WpeFileNameTake(f, filen, *(b->df->name + b->fw->nf));
          dirtmp = cn->f[cn->mxedt - 1]->dirct;
          len = strlen(dirtmp);
          /* The name as the project stores it: the folder already ends in
             its separator here, so the two parts are joined as they are. */
          if (strncmp(dirtmp, f->dirct, len) == 0)
            ftmp = wpe_fmt_dup("%s%s", f->dirct + len, filen);
          else
            ftmp = wpe_fmt_dup("%s%s", f->dirct, filen);
          if (ftmp == NULL)
            e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
          e_prj_add_named(fw, ftmp, f);
          c = AltN;
        }
        break;

      /* like save */
      case F2:
        c = AltS;
        break;
      /* leave file manager */
      case AltBl:
        c = WPE_ESC;

      default:
        /* not project management */
        if(b->sw != 5)
        {
          if(svdir != NULL)
          {
            /* go back to the saved directory */
            fm_change_folder(cn, NULL, svdir);

            /* determine current dir */
            dirtmp = WpeGetCurrentDir(f->ed);
            FREE(f->ed->dirct);
            f->ed->dirct = dirtmp;
          }


          /* the key dispatcher returns zero when something has happened
             and this means that the file-manager lost focus, just return */
#ifdef PROG
          if(!e_tst_dfkt(f, c) || (WpeIsProg() && !e_prog_switch(f, c)))
#else
          if(!e_tst_dfkt(f, c))
#endif
          {
            if(svdir != NULL)
            {
              FREE(svdir);
              svdir = NULL;
            }

            return(0);
          }
        }
        else if(c == WPE_ESC || e_is_list_close_key(f, c))
        {
          if(svdir != NULL)
          {
            /* go back to the saved directory */
            fm_change_folder(cn, NULL, svdir);

            /* determine current dir */
            dirtmp = WpeGetCurrentDir(cn);

            FREE(cn->dirct);
            cn->dirct = dirtmp;

            FREE(svdir);
            svdir = NULL;
          }

          /* close file manager */
          (void)e_window_close(f);

          return(WPE_ESC);
        }
        /* A window/menu switch key (Alt-W, Alt-0..9, function key) was
           pressed: close the add manager and let the switch happen, just
           like the non-project modes do above. Without this the add-to-
           project manager ignores such keys and spins. */
        else if(!e_tst_dfkt(f, c) || (WpeIsProg() && !e_prog_switch(f, c)))
          return(fm_left_behind(cn, f, sw, svdir));
        c = cold;
        break;
    }
  }

  /* change to saved directory and lets hope it works */
  if(svdir != NULL)
  {
    /* go back to the saved directory */
    fm_change_folder(cn, NULL, svdir);

    /* determine current dir */
    dirtmp = WpeGetCurrentDir(cn);

    FREE(cn->dirct);
    cn->dirct = dirtmp;

    FREE(svdir);
    svdir = NULL;
  }

  /* if in save mode or project management */
  if(f->save == 1 || b->sw == 5)
  {
    (void)e_window_close(f);
    return(WPE_ESC);
  }
  else
  {
    (void)e_window_close(f);
    if(open_prj)
    {
      if(new_prj)
        e_create_project(cn, prj_path);
      else
        e_open_picked_project(cn, prj_path);
    }
    return(0);
  }
}


/* The longest line Grep searches: a file with no line end (a binary, a
   minified script) is not read into memory whole, its first bytes are
   searched as the line they begin. */
#define E_GREP_LINE_MAX    (1 << 20)
#define E_GREP_LINE_FIRST  256

/**
 * e_grep_room - Make room for one more byte of a line being read.
 * @line/@cap: the line's buffer and its size; @len: the bytes it holds.
 * Return: 1, or 0 out of memory.
 */
static int e_grep_room(char **line, size_t *cap, size_t len)
{
  char *bigger;
  size_t want = *cap ? *cap * 2 : E_GREP_LINE_FIRST;

  if(len + 1 < *cap)
    return(1);
  if((bigger = realloc(*line, want)) == NULL)
    return(0);
  *line = bigger;
  *cap = want;
  return(1);
}

/**
 * e_grep_read_line - Read the next line of a file, whole.
 * @fp: the file; @line/@cap: the buffer, grown as needed and kept between
 * calls; @len: receives the line's bytes without its line end.
 *
 * Grep gives each line to the search as a line, so `^`, `$` and a match
 * across the old 255 byte pieces mean what they say.  A line past
 * E_GREP_LINE_MAX is read to its end and only its start is kept.
 * Return: 1 with a line, 0 at the end of the file (or out of memory).
 */
static int e_grep_read_line(FILE *fp, char **line, size_t *cap, size_t *len)
{
  int c;

  *len = 0;
  while((c = getc(fp)) != EOF && c != '\n')
  {
    if(*len >= E_GREP_LINE_MAX)
      continue;
    if(!e_grep_room(line, cap, *len))
      return(0);
    (*line)[(*len)++] = (char)c;
  }
  if(c == EOF && *len == 0)
    return(0);
  if(!e_grep_room(line, cap, *len))
    return(0);
  (*line)[*len] = '\0';
  return(1);
}

/* The lines of a file Grep reads between two looks at the keys. */
#define GREP_LINES_PER_ASK 256

/**
 * WpeGrepFile - Does the Find text of @fd occur in the file @file?
 *
 * Search > Grep lists the files with an occurrence.  Each line is a whole
 * line to the search, so `^` and `$` are its ends and a whole word is a word
 * on that line, with the rules of Find.
 * Return: 1 when it occurs, 0 when it does not (or the file cannot be read),
 * -1 when the Find text is a regular expression that does not compile.
 */
int WpeGrepFile(char *file, const FIND *fd)
{
  FILE           *fp;
  char           *line = NULL;
  size_t          cap = 0, len;
  WpeRowHit       hit;
  int             rc;
  unsigned long   lines = 0;

  if(wpe_read_file_silent(file) || (fp = fopen(file, "r")) == NULL)
    return(0);

  while(e_grep_read_line(fp, &line, &cap, &len))
  {
    if((++lines % GREP_LINES_PER_ASK) == 0 && e_work_stop())
    {
      free(line);
      fclose(fp);
      return(0);            /* the file was not read through: it is not listed */
    }
    rc = wpe_rowfind_row(fd, (unsigned char *)line, len,
                         WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE, 0,
                         len, 0, &hit);
    if(rc != 0)
    {
      free(line);
      fclose(fp);
      return(rc);
    }
  }
  free(line);
  fclose(fp);
  return(0);
}

/**
 * fm_look_first - Look at @path before a command acts on it, as a work the user can stop.
 * @f: the window; @what: the command in the user's words; @follow: a link is followed; @buf: what was seen.
 * Return: 0 seen; the errno when it cannot be; -1 when Esc stopped it, which has been said.
 *
 * What the user gets: in a folder that answers slowly an Esc typed after the command is
 * its stop: nothing has been done yet, and nothing is.
 */
static int fm_look_first(FENSTER *f, const char *what, const char *path, int follow, struct stat *buf)
{
  WpeWork work;
  int     err, stopped;

  e_work_begin(&work, what, WPE_WORK_DROPS_KEYS);
  err = (follow ? stat(path, buf) : lstat(path, buf)) != 0 ? errno : 0;
  stopped = fm_look_ends(f, &work);
  return(stopped ? -1 : err);
}

/**
 * fm_look_ends - The looks before a command are over: the work @work ends, and a stop is said.
 * Return: 1 when the user stopped it, else 0.
 */
static int fm_look_ends(FENSTER *f, WpeWork *work)
{
  int stopped;

  /* looks that took long are said, also at their end: the keys pressed again meanwhile, because
     nothing seemed to happen, then go, where a second Remove would take the next file */
  (void)e_work_step();
  stopped = e_work_finish();
  (void)e_work_end(work);
  if(stopped)
    e_work_say_end(f, stopped, FM_LOOK_STOPPED);
  else
    e_work_keys_carry();
  return(stopped);
}

/**
 * fm_look_for_attributes - Look at the file @filen for the Attributes box, as fm_look_first does.
 * @shown, @name: what tells later that the name still stands for the file; @st: what the box shows.
 * Return: as fm_look_first.
 *
 * The record of the file the dialog shows (a link followed) is taken BEFORE
 * the stat whose mode the dialog shows: if the name changes hands between
 * the two, the record is of the old file, the nine switches show the new
 * one, and Ok is refused instead of changing a file nobody was shown.
 * What the name itself is decides whether a later refusal may say a link
 * took it.
 */
static int fm_look_for_attributes(FENSTER *f, const char *filen, WpeSeen *shown, WpeNameSeen *name,
                                  struct stat *st)
{
  WpeWork work;
  int     err;

  e_work_begin(&work, FM_ATTR_WHAT, WPE_WORK_DROPS_KEYS);
  (void)wpe_seen_look_name(filen, 1, shown);
  if(!e_work_stop())
    wpe_write_name_seen(filen, name);
  err = (!e_work_stop() && stat(filen, st) != 0) ? errno : 0;
  return(fm_look_ends(f, &work) ? -1 : err);
}

/**
 * WpeMakeNewDir - Make the folder "new.dir" inside the File Manager's
 * folder, or accept it when it is already there.
 * @f: the File Manager's window.
 *
 * The user gets "new.dir" in the folder shown, with a separator added only
 * when the folder name lacks one.  An empty folder name gives "new.dir" (the
 * rule of wpe_path_join_dup, frozen by the row "join_dup empty folder" of
 * tests/test_path.c; the code before it built "/new.dir" after reading the
 * byte before the name).
 * Return: 0 when the folder exists or was made, else 1 or the refusal; -1
 * when Esc stopped the look at it.
 */
int WpeMakeNewDir(FENSTER *f)
{
  char           *dirct;
  int             msk, mode, ret;
  struct stat     buf;
  WpeFileOpOutcome o;

  umask(msk = umask(077));
  mode = 0777 & ~msk;

  /* A folder name that is empty gives "new.dir" (the path owner adds a
     separator after a folder, never before a name alone). */
  if((dirct = wpe_path_join_dup(f->dirct, E_NEW_DIR_NAME)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

  /* check existence and status (whether it is directory) */
  if((ret = fm_look_first(f, FM_MKDIR_WHAT, dirct, 1, &buf)) < 0)
  {
    FREE(dirct);
    return(ret);
  }
  if(ret != 0)
  {
    if((ret = wpe_fileop_mkdir(dirct, mode, &o)) != 0)
      fm_say(f, &o);
  }
  else
  {
    /* check whether the existing file is a directory */
    if(!(buf.st_mode & S_IFDIR))
    {
      e_error(e_msg[ERR_NEWDIREXIST], 0, f->ed->fb);
      ret = 1;
    }
    else
      ret = 0;
  }

  FREE(dirct);
  return(ret);
}

int WpeFileDirAttributes(char *filen, FENSTER * f)
{
  struct stat     buf;
  WpeSeen         shown;
  WpeNameSeen     seen;
  int             mode, ret, rc;
  W_OPTSTR       *o;
  WpeFileOpOutcome fo;

  if((ret = fm_look_for_attributes(f, filen, &shown, &seen, &buf)) != 0)
  {
    if(ret > 0)
      e_say_path_refused(f, "file", filen, ret);
    return 1;
  }
  mode = buf.st_mode;
  if((o = e_init_opt_kst(f)) == NULL)
    return(1);
  o->xa = 14;
  o->ya = 4;
  o->xe = 62;
  o->ye = 13;
  o->bgsw = AltO;
  o->name = "Attributes";
  o->crsw = AltO;
  e_add_txtstr(3, 2, "User:", o);
  e_add_txtstr(33, 2, "Other:", o);
  e_add_txtstr(18, 2, "Group:", o);
  e_add_sswstr(4, 3, 0, AltR, mode & 256 ? 1 : 0, "Read   ", o);
  e_add_sswstr(4, 4, 0, AltW, mode & 128 ? 1 : 0, "Write  ", o);
  e_add_sswstr(4, 5, 1, AltX, mode & 64 ? 1 : 0, "EXecute", o);
  e_add_sswstr(19, 3, 2, AltA, mode & 32 ? 1 : 0, "ReAd   ", o);
  e_add_sswstr(19, 4, 2, AltI, mode & 16 ? 1 : 0, "WrIte  ", o);
  e_add_sswstr(19, 5, 0, AltE, mode & 8 ? 1 : 0, "Execute", o);
  e_add_sswstr(34, 3, 3, AltD, mode & 4 ? 1 : 0, "ReaD   ", o);
  e_add_sswstr(34, 4, 3, AltT, mode & 2 ? 1 : 0, "WriTe  ", o);
  e_add_sswstr(34, 5, 4, AltU, mode & 1, "ExecUte", o);
  e_add_bttstr(12, 7, 1, AltO, " Ok ", NULL, o);
  e_add_bttstr(29, 7, -1, WPE_ESC, "Cancel", NULL, o);
  ret = e_opt_kst(o);
  if(ret != WPE_ESC)
  {
    mode = (o->sstr[0]->num << 8) + (o->sstr[1]->num << 7) +
      (o->sstr[2]->num << 6) + (o->sstr[3]->num << 5) +
      (o->sstr[4]->num << 4) + (o->sstr[5]->num << 3) +
      (o->sstr[6]->num << 2) + (o->sstr[7]->num << 1) +
      o->sstr[8]->num;
    rc = wpe_fileop_chmod_shown(filen, &shown, &seen, (mode_t)mode, &fo);
    fm_say(f, &fo);
    freeostr(o);
    return(rc != 0 ? 1 : 0);
  }
  freeostr(o);
  return(0);
}

/* determines the current working directory,
   it returns the string
   in case of an error - if the directory cannot be accessed try to access HOME,
                         if it is impossible, give it up and exit with "system error"
                       - otherwise exit with "system error"
 */
char *WpeGetCurrentDir(ECNT *cn)
{
  int allocate_size;
  char *current_dir = NULL, *check_dir, *dirtmp;
  short home;

  home = 0;
  allocate_size = 256;
  if ((current_dir = (char *)WpeMalloc(allocate_size + 1)) == NULL)
  {
   e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
   return NULL;
  }

  do
  {
    /* allocate space for the directory name */
    if ((current_dir = (char *)WpeRealloc(current_dir, allocate_size + 1)) == NULL)
    {
     e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
     return NULL;
    }

    check_dir = getcwd(current_dir, allocate_size);
    if(check_dir == NULL)
    {
      switch(errno)
      {
        case EACCES:  /* directory cannot be read */
          if (home == 0)
          {
            e_error(e_msg[ERR_WORKDIRACCESS], 0, cn->fb);

            /* we cannot determine where we are, try the home */
            fm_stand_at_home(cn);

            home = 1;
          }
          else
            e_error(e_msg[ERR_SYSTEM], 1, cn->fb); /* will not return */
          break;
        case EINVAL:  /* size is equal to 0 */
          allocate_size = 256; /* impossible !!! */
          break;
        case ERANGE:  /* not enough space for the pathname */
          allocate_size <<= 1;
          break;
        default:      /* System error */
          e_error(e_msg[ERR_SYSTEM], 1, cn->fb); /* will not return */
          break;
      }
    }
  } while (check_dir == NULL);

  if (current_dir[strlen(current_dir) - 1] != DIRC)
   strcat(current_dir, DIRS);
  return(current_dir);
}

/* It always returns the assembled file path, except
   when it is in wastebasket mode and there is an error, return NULL */
char *WpeAssemblePath(char *pth, struct dirfile *cd, struct dirfile *dd, int n, 
                      FENSTER *f)
{
  int             i = 0, k = 0, j = 0, t;
  char           *adir= NULL;  /* assembled directory */
  int             totall = 0;

#ifdef UNIX
  if (!strcmp(cd->name[0], "Wastebasket"))
  {
    if ((adir = WpeWastebasketDir(f->ed)))
    {
      totall = strlen(adir) + 16;
      if ((adir = REALLOC(adir, totall)) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, f->fb);

      strcat(adir, DIRS);
      i = strlen(adir);
      k++;
    }
    else
      return NULL;       /* no wastebasket, said */
  }
#endif
  for(; k <= n && k < cd->anz; i++, j++)
  {
    if(i >= totall-1)
    {
      totall += 16;
      if((adir = REALLOC(adir, totall)) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, f->fb);
    }
    *(adir + i) = *(*(cd->name + k) + j);

    if(*(adir + i) == '\0' || *(adir + i) == DIRC)
    {
      *(adir + i) = DIRC;
      k++;
      j = -1;
    }
  }
  if(n >= k)
  {
    t = n - cd->anz;
    j = 0;

    do
    {
      if(i >= totall-2)
      {
        totall += 16;
        if((adir = REALLOC(adir, totall)) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, f->fb);
      }
      *(adir + i) = *(*(dd->name + t) + j);
      i++;
      j++;
    }
    while(*(adir + i - 1) != '\0');

/*
    for(j = 0; (*(pth + i) = *(*(dd->name + t) + j)) != '\0'; i++, j++)
      ;
*/

  }
  if(n == 0 || n >= k)
    i++;
  *(adir + i - 1) = '\0';
  return(adir);
}


/* create tree structure up to working directory */
struct dirfile *WpeCreateWorkingDirTree(int sw, ECNT *cn)
{
  struct dirfile *df;
  char           *buf;
  char           *tmp, *tmp2;
  char          **dftmp;
  int             buflen = 256;
  int             maxd = 10;    /* inital number of directory levels */
  int             i, j, k;

  buf = WpeGetCurrentDir(cn);

  buflen = strlen(buf);
  if((tmp = MALLOC(buflen+1)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  /* initialise directory list */
  if(   ((df = MALLOC(sizeof(struct dirfile))) == NULL)
     || ((df->name = MALLOC(sizeof(char *) * maxd)) == NULL) )
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  df->anz = 0;

  if(sw == 1)                        /* file-manager open to wastebasket */
  {
    /* instead of saving the real wastebasket dir into the structure
       the "Wastebasket" name will appear */
    if((tmp2 = WpeWastebasketDir(cn)) == NULL)
      i = 0;                                     /* no wastebasket, said */
    else
    {
      i = strlen(tmp2);
      /* increase the level in the dir tree */
      df->anz = 1;
      /* save the name into first level */
      if((*(df->name) = MALLOC(12 * sizeof(char))) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
      strcpy(*(df->name), "Wastebasket");

      if(!strncmp(tmp2, buf, i) && buf[i])
      {
        FREE(tmp2);
        i++;
      }
      else
      {
        FREE(tmp2);
        FREE(buf);
        FREE(tmp);
        return(df);
      }
    }
  }
  else
  {
    i = 0;
  }


  for(j = 0; i <= buflen; i++, j++)
  {
    tmp[j] = buf[i];
    /* if directory separator or end of string */
    if(tmp[j] == DIRC || tmp[j] == '\0')
    {
      /* The path ends in a separator: every folder is saved.  Leave the loop
         so the two work buffers are freed below, as on every other way out. */
      if(buf[i] == '\0' && j == 0)
        break;
      if(df->anz == 0)  /* for the very first time save the '/' sign */
        j++;
      tmp[j] = '\0';

      /* if we need more space for the directories */
      if(df->anz >= maxd)
      {
        maxd += 10;
        dftmp = df->name;
        if((df->name = MALLOC(sizeof(char *) * maxd)) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
        for(k = 0; k < maxd - 10; k++)
          *(df->name + k) = *(dftmp + k);
        FREE(dftmp);
      }
      /* save the current directory */
      if((*(df->name + df->anz) = MALLOC((strlen(tmp) + 1) * sizeof(char))) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
      strcpy(*(df->name + df->anz), tmp);
      df->anz++;
      j = -1;
    }
  }
  FREE(buf);
  FREE(tmp);
  return(df);
}

/**
 * WpeFolderTreeRead - Read the folders beside the File Manager's file list, as
 * a work the user can stop.
 * @f: the File Manager's window; @b: its buffers (the tree's window is b->dw);
 * @path: the folder and its pattern (SUDIR for every folder in it).
 *
 * What the user gets: Esc ends the reading of a folder with a great many
 * entries, the tree keeps the folders read so far, and its label says
 * "DirTree (stopped):" for as long as the File Manager is shown.  The keys
 * typed meanwhile are dropped and counted, as for the file list.
 * Return: the folders read.
 */
struct dirfile *WpeFolderTreeRead(FENSTER *f, FLBFFR *b, char *path)
{
 WpeWork         work;
 struct dirfile *dd;
 int             hidden = 0;

 if (wpe_fm_flopt(f) & FM_SHOW_HIDDEN_DIRS)
  hidden = 1;
 e_work_begin(&work, FM_TREE_WHAT, WPE_WORK_DROPS_KEYS);
 dd = e_find_dir(path, hidden);
 b->dw->stopped = e_work_end(&work);
 e_work_say_end(f, b->dw->stopped, FM_TREE_STOPPED);
 return(dd);
}

/**
 * WpeFileListFill - List the files of a pattern and give the list window the
 * rows that show them and the names the files have.
 * @names: receives the matching names; @fw: the file list window, which gets
 * its rows (df) and the same names (names); @pattern: the folder and pattern
 * as the user typed them; @fmode: the hidden-files bit; @sw: the sort and
 * display mode of the rows; @cn: the editor.
 *
 * The one place a file list is built, so the rows and the names they stand
 * for are never set apart: a command, a type-ahead and the status row read
 * the names, and a list built by another path left them pointing at a freed
 * list.  The sizes and dates beside each name are looked at in the folder the
 * names were read from, so a typed "sub/*.c" shows the numbers of the files
 * in "sub", not those of a file of the same name in the working folder.
 */
void WpeFileListFill(struct dirfile **names, FLWND *fw, char *pattern, int fmode, int sw, ECNT *cn)
{
 WpeFileLooks    looks;
 WpeWork         work;

 e_work_begin(&work, FM_LIST_WHAT, WPE_WORK_DROPS_KEYS);
 *names = e_find_files(pattern, fmode, &looks);
 fw->df = WpeGraphicalFileList(*names, &looks, sw, cn);
 fw->names = *names;
 wpe_file_looks_free(&looks);
 fw->stopped = e_work_end(&work);
 /* The label of the list says it is not whole for as long as it is shown; the
    row says it once, with the keys that were not used. */
 if (cn->mxedt >= 1)
  e_work_say_end(cn->f[cn->mxedt], fw->stopped, FM_LIST_STOPPED);
}

/**
 * WpeOrderListByNumber - Put the rows of a list in the order of their numbers.
 * @edf: the rows shown; @df: the names they stand for; @num: the time or size
 * of each, in the same order; @cn: the editor.
 *
 * The largest number comes first and rows with equal numbers keep their
 * order.  The two lists move together, so a row still names its file.
 */
static void WpeOrderListByNumber(struct dirfile *edf, struct dirfile *df, const int *num, ECNT *cn)
{
 WpeOrderRow *rows;
 int          i;

 if ((rows = MALLOC(df->anz * sizeof(WpeOrderRow))) == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
 for (i = 0; i < df->anz; i++)
 {
  rows[i].shown = edf->name[i];
  rows[i].name = df->name[i];
  rows[i].num = num[i];
 }
 if (wpe_order_rows(rows, df->anz) != 0)
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
 for (i = 0; i < df->anz; i++)
 {
  edf->name[i] = rows[i].shown;
  df->name[i] = rows[i].name;
 }
 FREE(rows);
}

struct dirfile *WpeGraphicalFileList(struct dirfile *df, const WpeFileLooks *looks, int sw, ECNT *cn)
{
 struct dirfile *edf;
 char           *stmp, str[E_FILE_INFO_ROW_SIZE];
 int             i, *num, column;
 const WpeFileLook *look;

 /* allocate the same structure as the argument */
 if ((edf = MALLOC(sizeof(struct dirfile))) == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

 edf->anz = df->anz;
 edf->name = NULL;

/* OSF and AIX fix, for malloc(0) they return NULL */
 if (df->anz)
 {
  if ((edf->name = MALLOC(df->anz * sizeof(char *))) == NULL)
   e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  if ((num = MALLOC(df->anz * sizeof(int))) == NULL)
   e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  column = e_file_info_name_cells(df->name, df->anz);
  for (i = 0; i < df->anz; i++)
  {
   look = (looks != NULL && i < looks->n) ? looks->row + i : NULL;
   e_file_info(look, *(df->name + i), str, sizeof str, num + i, sw, column);
   if ((*(edf->name + i) = MALLOC(strlen(str) + 1)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
   strcpy(*(edf->name + i), str);
  }

  /* sort by time or size mode */
  if (sw & 3)
   WpeOrderListByNumber(edf, df, num, cn);

  FREE(num);

  /* reverse order */
  if (sw & 4)
  {
   for (i = 0; i < (df->anz) / 2; i++)
   {
    stmp = edf->name[i];
    edf->name[i] = edf->name[edf->anz - i - 1];
    edf->name[edf->anz - i - 1] = stmp;
    stmp = df->name[i];
    df->name[i] = df->name[df->anz - i - 1];
    df->name[df->anz - i - 1] = stmp;
   }
  }
 }

 return(edf);
}

/**
 * WpeTreeLabel - One row of the directory tree: indentation, branch, name.
 * @indent: how many blanks come first; @lead/@glyph: the blank and the branch
 * drawing in front of the name; @name: the folder's name.
 *
 * The row lives on the heap at its own length.  It is as long as the folder
 * is deep (two blanks per level) plus a name of up to WPE_NAME_MAX bytes, so
 * no fixed buffer holds every row the file manager can be asked to draw.
 * Return: the row, or NULL when out of memory.
 */
static char *WpeTreeLabel(int indent, const char *lead, const char *glyph, const char *name)
{
  int             pad = indent > 0 ? indent : 0;

  return(wpe_fmt_dup("%*s%s%s%s", pad, "", lead, glyph, name));
}

/**
 * WpeTreeRootText - What the first row of the directory tree shows.
 * @first: the first folder of the path: "/" is drawn as "Root".
 */
static const char *WpeTreeRootText(const char *first)
{
#ifndef DJGPP
  if(*first == DIRC && *(first + 1) == '\0')
    return("Root");
#endif
  return(first);
}

struct dirfile *WpeGraphicalDirTree(struct dirfile *cd, struct dirfile *dd, ECNT *cn)
{
  struct dirfile *edf;
  const char     *glyph;
  int             i = 0;

  if((edf = MALLOC(sizeof(struct dirfile))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

  /* for the OSF and AIX this should never be zero, we are always somewhere */
  if(cd->anz + dd->anz > 0)
  {
    if((edf->name = MALLOC((cd->anz + dd->anz) * sizeof(char *))) == NULL)
      e_error(e_msg[ERR_LOWMEM], 1, cn->fb);

    for(i = 0; i < cd->anz; i++)
    {
      if(!i)
        *(edf->name + i) = WpeTreeLabel(0, "", "", WpeTreeRootText(*(cd->name + i)));
      else
      {
        if(i == cd->anz - 1 && dd->anz < 1)
          glyph = e_tree_branch(1);
        else if(i == cd->anz - 1)
          glyph = e_tree_branch(2);
        else
          glyph = e_tree_branch(0);
        *(edf->name + i) = WpeTreeLabel(2 * (i - 1), "", glyph, *(cd->name + i));
      }
      if(*(edf->name + i) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
    }

    for(; i < cd->anz + dd->anz; i++)
    {
      if(i == cd->anz + dd->anz - 1)
        glyph = e_tree_branch(4);
      else
        glyph = e_tree_branch(3);
      *(edf->name + i) = WpeTreeLabel(2 * (cd->anz - 2), " ", glyph, *(dd->name + (i - cd->anz)));
      if(*(edf->name + i) == NULL)
        e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
    }
  }

  edf->anz = i;
  return(edf);
}

/**
 * WpeWastebasketDir - The folder of the removed files, made when it is not there.
 * @cn: the desktop the failure is shown on.
 * Return: its name in new memory, or NULL after telling the user why not.
 *
 * The folder is the owner's (we_fileop.c): made private, opened without
 * following a link, and checked to be the user's own.
 */
static char *WpeWastebasketDir(ECNT *cn)
{
  char             path[WPE_PATH_SIZE], text[WPE_FILEOP_SENTENCE_MAX];
  WpeFileOpOutcome o;
  char            *copy;

  if(wpe_fileop_wastebasket(path, sizeof path, &o) != 0)
  {
    if(wpe_fileop_sentence(text, sizeof text, &o) != 0)
      e_error(text, 0, cn->fb);
    return(NULL);
  }
  if((copy = MALLOC(strlen(path) + 1)) == NULL)
  {
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
    return(NULL);
  }
  memcpy(copy, path, strlen(path) + 1);
  return(copy);
}

/**
 * WpeDelWastebasket - Empty the wastebasket for good.
 * @f: the window.
 * Return: 0, or 1 when something failed.
 *
 * Runs under options of its own (hidden files too, no questions, no second
 * trip to the wastebasket) without changing the user's.
 */
int WpeDelWastebasket(FENSTER *f)
{
  char            *tmp;
  int             ret, opt = FM_SHOW_HIDDEN_FILES | FM_SHOW_HIDDEN_DIRS |
                             FM_MOVE_OVERWRITE | FM_REKURSIVE_ACTIONS;

  WpeMouseChangeShape(WpeWorkingShape);
  if ((tmp = WpeWastebasketDir(f->ed)))
  {
    ret = fm_remove_dir(tmp, f, opt);
    FREE(tmp);

    /* Unfortunately there is this racing condition, so
       this is necessary to get back the deleted wastebasket. */
    if ((tmp = WpeWastebasketDir(f->ed)))
    {
      FREE(tmp);
      ret = 0;
    }
    else
      ret = 1;
  }
  else
    ret = 1;
  WpeMouseRestoreShape();
  return(ret);
}

int WpeShowWastebasket(FENSTER *f)
{
  return(WpeCallFileManager(6, f));
}

/**
 * WpeWastebasketEmptyAtExit - Empty the wastebasket as the editor ends, when
 * the user chose "delete at exit".
 * @f: a window of the desktop.
 * Return: 0, or 1 when the removal failed (the user was told why).
 *
 * Runs after the quit's one question said GO and the windows are closed, and
 * asks nothing: that option has always deleted without a question.  With the
 * option "prompt" the question is a check box of the quit's own box (the
 * kind registered by WpeWastebasketEndworkRegister), so nothing is removed
 * here.  A failed removal is said and does not keep the editor.
 */
int WpeWastebasketEmptyAtExit(FENSTER *f)
{
  if(!FM_EMPTIES_AT_EXIT(f->ed->flopt))
    return(0);
  return(WpeDelWastebasket(f));
}


/**
 * fm_folder_has_entries - Does the folder hold anything?
 * @path: the folder.
 *
 * The "Delete Directory" question is for a folder that has something to
 * delete; an empty one goes without it.
 */
static int fm_folder_has_entries(const char *path)
{
  WpeReadAsk     ask = WPE_READ_ASK_FOLDER(FM_FOLDER_WHAT);
  WpeReadOutcome o;
  DIR           *d = wpe_read_folder(path, &ask, &o);
  struct dirent *e;
  int            found = 0;

  if(d == NULL)
    return(0);
  while(!found && (e = readdir(d)) != NULL)
    found = strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
  closedir(d);
  return(found);
}

/**
 * fm_wastebasket_entries - How many entries the wastebasket holds now.
 * @own: receives how many of them the user removed, all but the folders of
 * the assistant's reverts.
 * Return: their number; 0 for an empty one, one that is not there and one
 * that cannot be read.  Only looks: it never makes the folder.
 */
static int fm_wastebasket_entries(int *own)
{
  WpeReadAsk     ask = WPE_READ_ASK_FOLDER(FM_FOLDER_WHAT);
  WpeReadOutcome o;
  char           home[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
  DIR           *d;
  struct dirent *e;
  int            n = 0;

  *own = 0;
  if(wpe_user_home(home, sizeof home) != 0 ||
     wpe_path_join(path, sizeof path, home, WPE_FILEOP_WASTEBASKET) != 0)
    return(0);
  d = wpe_read_folder(path, &ask, &o);
  if(d == NULL)
    return(0);
  while((e = readdir(d)) != NULL)
    if(strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
    {
      n++;
      *own += !wpe_fileop_heap_is_one(dirfd(d), e->d_name);
    }
  closedir(d);
  return(n);
}

/**
 * fm_wastebasket_count - How many entries the quit's question is about.
 * Return: the entries when the option is "prompt" and the user removed one of
 * them, else 0: "delete at exit" has always removed them without a question.
 *
 * What the user gets: who removes nothing in the File Manager is not asked at
 * every quit because a revert put a file there.  When the question comes, it
 * is about all there is, for it empties all.
 */
static int fm_wastebasket_count(void)
{
  int own, n;

  if(WpeEditor == NULL || !(WpeEditor->flopt & FM_PROMPT_DELETE))
    return(0);
  n = fm_wastebasket_entries(&own);
  return(own > 0 ? n : 0);
}

/**
 * fm_wastebasket_say - The quit box's check box about the wastebasket.
 * @out/@n: the storage; @count: how many entries it holds.
 */
static void fm_wastebasket_say(char *out, size_t n, int count)
{
  (void)wpe_fmt_shown(out, n, "Empty wastebasket (%d)", count);
}

/**
 * fm_wastebasket_settle - Empty the wastebasket when its check box is on.
 * @on: the check box's state, off unless the user switched it on.
 * Return: 0 always: a removal that fails is said by its owner and does not
 * keep the editor from ending.
 */
static int fm_wastebasket_settle(int on)
{
  if(on && WpeEditor != NULL)
    (void)WpeDelWastebasket(WpeEditor->f[0]);
  return(0);
}

/**
 * WpeWastebasketEndworkRegister - Name the wastebasket in the quit's question.
 *
 * Called once at start.  What the user gets: with the option "prompt" the
 * quit's one box carries "Empty wastebasket (N)" as a check box,
 * off, instead of a second question after every window is closed.
 */
void WpeWastebasketEndworkRegister(void)
{
  static const WpeEndworkKind wastebasket = {
    .id = "wastebasket",
    .fate = WPE_ENDWORK_CHOICE,
    .count = fm_wastebasket_count,
    .say = fm_wastebasket_say,
    .settle = fm_wastebasket_settle
  };

  (void)wpe_endwork_register(&wastebasket);
}

/**
 * fm_dir_into_wastebasket - Move a folder, whole, into the wastebasket under a free name.
 * @dirct: the folder; @f: the window; @opt: the options the removal runs under.
 * Return: 0, or 1 when it failed (the user has been told).
 *
 * Never over an earlier folder of the same name there: the second one is
 * `name.1`.
 */
static int fm_dir_into_wastebasket(char *dirct, FENSTER *f, int opt)
{
  char             slot[WPE_PATH_SIZE];
  WpeFileOpOutcome o;

  if(wpe_fileop_wastebasket_slot(dirct, slot, sizeof slot, &o) != 0)
  {
    fm_say(f, &o);
    return(1);
  }
  return(fm_run_as(f, WPE_FILEOP_MOVE, dirct, slot, opt, FM_SOURCE_FOLDER));
}

/**
 * fm_remove_dir - Remove a folder, whole.
 * @dirct: the folder; @f: the window; @opt: the options of this removal.
 * Return: 0, or 1 when the user stopped it or something failed.
 *
 * With Remove into the wastebasket the folder goes there in one move.
 * Otherwise it is removed with everything in it, hidden files and files the
 * panel's pattern does not show included, after the "Delete Directory"
 * dialog when the Remove option asks: Cancel ends it, and the answer says
 * whether each file is asked about.  A link inside is removed as a link and
 * the folder it points to is never entered.  The user's own options are
 * never changed here.
 */
static int fm_remove_dir(char *dirct, FENSTER * f, int opt)
{
  int ret;

  if((opt & FM_REMOVE_INTO_WB) && !wpe_fileop_in_wastebasket(dirct))
    return(fm_dir_into_wastebasket(dirct, f, opt));

  if((opt & FM_REMOVE_PROMPT) && fm_folder_has_entries(dirct))
  {
    if((ret = WpeDirDelOptions(f)) < 0)
      return(1);
    if(ret)
      opt |= FM_REMOVE_PROMPT;
    else
      opt &= ~FM_REMOVE_PROMPT;
  }
  return(fm_run_as(f, WPE_FILEOP_REMOVE, dirct, NULL, opt, FM_SOURCE_FOLDER));
}

/**
 * fm_say_removed - Say on the status row what Remove did, with the name.
 * @f: the window; @name: what was removed.
 *
 * Alt-R acts at once: into the wastebasket, where it can be taken back, with
 * no question, or for good after the question the option asks.  The user is
 * told which, and of what, so a key pressed on the wrong row is seen.
 */
static void fm_say_removed(FENSTER *f, const char *name, int into_wastebasket)
{
  char line[WPE_PATH_SIZE + 64];

  if(into_wastebasket)
    (void)WPE_FMT_SHOWN(line, "%s moved to the wastebasket", name);
  else
    (void)WPE_FMT_SHOWN(line, "%s deleted", name);
  e_status_say_until_key(f, line);
}

/**
 * WpeRemove - Remove the file or folder the user chose in a panel.
 * @file: its name; @f: the window.
 * Return: 0, or 1 when it failed or the user stopped it.
 *
 * A file, a link or anything that is not a folder is one operation of the
 * owner of names (into the wastebasket, after a question, or for good as
 * the Remove option says).  A folder goes through the folder walk.
 */
int WpeRemove(char *file, FENSTER * f)
{
  struct stat     lbuf;
  int             ret;
  int             into_wb;

  if((ret = fm_look_first(f, fm_work_words(WPE_FILEOP_REMOVE), file, 0, &lbuf)) != 0)
  {
    if(ret > 0)
      e_say_path_refused(f, "file", file, ret);
    return 1;
  }

  into_wb = (wpe_fm_flopt(f) & FM_REMOVE_INTO_WB) && !wpe_fileop_in_wastebasket(file);
  WpeMouseChangeShape(WpeWorkingShape);
  if(S_ISDIR(lbuf.st_mode))
    ret = fm_remove_dir(file, f, wpe_fm_flopt(f));
  else
    ret = fm_run_as(f, WPE_FILEOP_REMOVE, file, NULL, wpe_fm_flopt(f), FM_SOURCE_FILE);
  WpeMouseRestoreShape();
  /* 0 is also the answer No, which leaves the file: only what is gone is said to be. */
  if(ret == 0 && lstat(file, &lbuf) != 0 && errno == ENOENT)
    fm_say_removed(f, file, into_wb);
  return(ret);
}


/* --- The File Manager's side of the owner of names (we_fileop.c) -----------
   The owner copies, moves, links and removes a file and says what became
   of it; these functions give it the user's options as a policy, the
   dialog that asks, and the place where the sentence is shown. */

/**
 * fm_ask - The owner's question as the File Manager's Yes/No dialog.
 * @ctx: the window; @question: the text.
 * Return: the owner's answer.  Esc stops the operation.
 */
static int fm_ask(void *ctx, const char *question)
{
  int key;

  e_work_pause();                  /* a question is not the work: what is typed with the answer is the user's */
  key = e_message(1, (char *)question, (FENSTER *)ctx);
  e_work_resume();
  if(key == 'Y')
    return(WPE_FILEOP_ANSWER_YES);
  if(key == WPE_ESC)
    return(WPE_FILEOP_ANSWER_STOP);
  return(WPE_FILEOP_ANSWER_NO);
}

/**
 * fm_progress - Show which entry of a folder operation is next, and ask
 * whether the user stopped it.
 * @ctx: the window; @verb: the operation; @src, @dst: the entry and where
 * it goes (empty for a removal).
 * Return: 1 when the user pressed Esc or Ctrl-C, else 0.
 *
 * Called by the owner between the entries of a folder.  The status row names
 * the entry and nothing waits: the work of the operation (fm_work_begin)
 * looks at the keys, as 1.5.30a polled for them, so a long copy of a folder
 * runs by itself and the user can still stop it.  Other keys typed meanwhile
 * are dropped when the operation ends, never replayed into the editor.
 */
static int fm_progress(void *ctx, const char *verb, const char *src, const char *dst)
{
  static const char hint[] = "  (Esc or Ctrl-C stops)";
  static const WpeRowKey stops = { "Esc or Ctrl-C", WPE_ESC, 0 };
  FENSTER *f = (FENSTER *)ctx;
  char     line[WPE_PATH_SIZE + 2 * WPE_PATH_SIZE + 64];

  if(dst[0] != '\0')
    snprintf(line, sizeof line, "%s %s %s%s", verb, src, dst, hint);
  else
    snprintf(line, sizeof line, "%s %s%s", verb, src, hint);
  e_row_keys(line, &stops, 1);
  e_status_say(f, line);
  e_work_row_shown();
  return(e_work_stop());
}

/**
 * fm_progress_done - Put the key hints back on the bottom row when a folder
 * operation is over, so the last file's name does not stay there.
 * @f: the window.
 */
static void fm_progress_done(FENSTER *f)
{
  if(f == NULL || f->fb == NULL)
    return;
  e_pr_uul(f->fb);
  e_refresh();
}

/**
 * fm_policy - The owner's policy from the File Manager's option word.
 * @p: receives it; @f: the window the questions are asked in; @opt: the
 * FM_ flags, a copy: nothing here changes the user's options.
 *
 * What a user chose in Options > File Manager becomes what a Copy, Move or
 * Link does with a name that is taken (ask, replace, leave it) and where a
 * replaced or removed file goes.  The bit named FM_TRY_HARDLINK is the row
 * "Always Symbolic Link" of the dialog.
 */
static void fm_policy(WpeFileOpPolicy *p, FENSTER *f, int opt)
{
  memset(p, 0, sizeof *p);
  if(opt & FM_MOVE_OVERWRITE)
    p->replace = WPE_REPLACE_ALWAYS;
  else if(opt & FM_MOVE_PROMPT)
    p->replace = WPE_REPLACE_ASK;
  else
    p->replace = WPE_REPLACE_NEVER;
  if(opt & FM_REMOVE_INTO_WB)
    p->remove = WPE_REMOVE_WASTEBASKET;
  else if(opt & FM_REMOVE_PROMPT)
    p->remove = WPE_REMOVE_ASK;
  else
    p->remove = WPE_REMOVE_NOW;
  p->hardlink_first = (opt & FM_TRY_HARDLINK) == 0;
  p->recursive = (opt & FM_REKURSIVE_ACTIONS) != 0;
  p->ask = fm_ask;
  p->progress = fm_progress;
  p->ctx = f;
}

/**
 * fm_say - Tell the user how a file operation ended.
 * @f: the window; @o: the outcome.
 *
 * A failure is a box with the paths, the step and the reason, and what is
 * left.  A "Don't overwrite" that left a file alone is one line on the
 * status row, so a copy that did nothing is not mistaken for a copy that
 * vanished.  A sentence longer than the status row shows would lose its
 * start there (the row keeps the end), so it is a box too, which wraps.
 * Nothing while the editor is ending and saving its copies.
 */
static void fm_say_dropped(FENSTER *f, const WpeFileOpOutcome *o, int dropped)
{
  char text[WPE_FILEOP_SENTENCE_MAX + E_WORK_KEYS_LINE_MAX];
  size_t used;

  if(e_emergency_save_running())
    return;
  used = (size_t)wpe_fileop_sentence(text, WPE_FILEOP_SENTENCE_MAX, o);
  if(used == 0 && dropped == 0)
    return;
  if(dropped > 0)
  {
    if(used > 0)
      text[used++] = ' ';
    e_work_keys_dropped_line(text + used, sizeof text - used, dropped);
  }
  if(o->status == WPE_FILEOP_FAILED || (int)strlen(text) > e_status_room())
    e_message(0, text, f);
  else
    e_status_say_until_key(f, text);
}

/** fm_say - fm_say_dropped for an operation that dropped no key. */
static void fm_say(FENSTER *f, const WpeFileOpOutcome *o)
{
  fm_say_dropped(f, o, 0);
}

/**
 * fm_work_words - What a file operation is called on the bottom row and in
 * the trace while it runs.
 * @kind: the operation.
 */
static const char *fm_work_words(WpeFileOpKind kind)
{
  switch(kind)
  {
    case WPE_FILEOP_COPY:
      return("Copy");
    case WPE_FILEOP_MOVE:
      return("Move");
    case WPE_FILEOP_LINK:
      return("Link");
    default:
      return("Remove");
  }
}

/** fm_do_file - The owner's operation @kind on one file (@dst unused by Remove).  Return: the owner's. */
static int fm_do_file(WpeFileOpKind kind, const char *src, const char *dst, const WpeFileOpPolicy *p,
                      WpeFileOpOutcome *o)
{
  switch(kind)
  {
    case WPE_FILEOP_COPY:
      return(wpe_fileop_copy(src, dst, p, o));
    case WPE_FILEOP_MOVE:
      return(wpe_fileop_move(src, dst, p, o));
    case WPE_FILEOP_LINK:
      return(wpe_fileop_link(src, dst, p, o));
    default:
      return(wpe_fileop_remove(src, p, o));
  }
}

/** fm_do_tree - The owner's operation @kind on a folder, whole (@dst unused by Remove).  Return: the owner's. */
static int fm_do_tree(WpeFileOpKind kind, const char *src, const char *dst, const WpeFileOpPolicy *p,
                      WpeFileOpOutcome *o)
{
  switch(kind)
  {
    case WPE_FILEOP_COPY:
      return(wpe_fileop_copy_tree(src, dst, p, o));
    case WPE_FILEOP_MOVE:
      return(wpe_fileop_move_tree(src, dst, p, o));
    case WPE_FILEOP_LINK:
      return(wpe_fileop_link_tree(src, dst, p, o));
    default:
      return(wpe_fileop_remove_tree(src, p, o));
  }
}

/**
 * fm_goes_whole - Is @src a folder that the operation @kind takes whole?
 *
 * A moved link is a file and moves as a link, whatever it leads to.
 */
static int fm_goes_whole(WpeFileOpKind kind, const char *src)
{
  struct stat buf;

  if(kind == WPE_FILEOP_MOVE && lstat(src, &buf) == 0 && S_ISLNK(buf.st_mode))
    return(0);
  return(stat(src, &buf) == 0 && S_ISDIR(buf.st_mode));
}

/**
 * fm_run_as - One operation under a copy of the options, then tell the user.
 * @f: the window; @kind: what to do; @src, @dst: the names (@dst unused by
 * Remove); @opt: the FM_ flags this operation runs under; @as: whether @src is
 * a file or a folder, or is to be looked at.
 * Return: 0 when it is done or the policy left things alone, 1 when it
 * failed or the user stopped it.
 *
 * The one place a Copy, Move, Link or Remove starts, from the panels, the
 * mouse and the folder walk alike.  The look at @src is part of the work: in a
 * folder that answers slowly an Esc typed during it stops the operation.  The
 * owner takes a folder whole and says how far it got when it stops.
 */
static int fm_run_as(FENSTER *f, WpeFileOpKind kind, const char *src, const char *dst, int opt, FmSourceIs as)
{
  WpeFileOpPolicy p;
  WpeFileOpOutcome o;
  WpeWork         work;
  int             rc;

  fm_policy(&p, f, opt);
  e_work_begin(&work, fm_work_words(kind), WPE_WORK_DROPS_KEYS);
  if(as == FM_SOURCE_UNSEEN)
    as = fm_goes_whole(kind, src) ? FM_SOURCE_FOLDER : FM_SOURCE_FILE;
  if(as == FM_SOURCE_FOLDER)
    rc = fm_do_tree(kind, src, dst, &p, &o);
  else
    rc = fm_do_file(kind, src, dst, &p, &o);
  e_work_end(&work);
  if(as == FM_SOURCE_FOLDER)
    fm_progress_done(f);
  fm_say_dropped(f, &o, e_work_keys_dropped());
  return(rc != 0 && o.status == WPE_FILEOP_FAILED ? 1 : 0);
}

/**
 * fm_kind_of_transfer - The owner's operation for a transfer number.
 * @sw: FM_TRANSFER_MOVE, _COPY or _LINK.
 */
static WpeFileOpKind fm_kind_of_transfer(int sw)
{
  if(sw == FM_TRANSFER_COPY)
    return(WPE_FILEOP_COPY);
  if(sw == FM_TRANSFER_LINK)
    return(WPE_FILEOP_LINK);
  return(WPE_FILEOP_MOVE);
}

/**
 * fm_transfer - Copy, move or link what the user named onto the name typed.
 * @file, @newname: the names; @f: the window; @sw: the transfer.
 * Return: 0 or 1 as fm_run_as.
 *
 * A folder goes through the owner's folder operation, whole; a moved link
 * is a file and moves as a link.  Everything else is one file operation
 * under the user's options.
 */
static int fm_transfer(char *file, char *newname, FENSTER *f, int sw)
{
  int ret;

  WpeMouseChangeShape(WpeWorkingShape);
  ret = fm_run_as(f, fm_kind_of_transfer(sw), file, newname, wpe_fm_flopt(f), FM_SOURCE_UNSEEN);
  WpeMouseRestoreShape();
  return(ret);
}

int e_rename(char *file, char *newname, FENSTER * f)
{
  return(fm_transfer(file, newname, f, FM_TRANSFER_MOVE));
}

int e_link(char *file, char *newname, FENSTER *f)
{
  return(fm_transfer(file, newname, f, FM_TRANSFER_LINK));
}


int e_copy(char *file, char *newname, FENSTER * f)
{
  return(fm_transfer(file, newname, f, FM_TRANSFER_COPY));
}


int WpeFileManagerOptions(FENSTER * f)
{
  int             ret;
  W_OPTSTR       *o = e_init_opt_kst(f);

  if(o == NULL)
    return(1);

  o->xa = 8;
  o->ya = 1;
  o->xe = 69;
  o->ye = 22;
  o->bgsw = AltO;
  o->name = "File-Manager-Options";
  o->crsw = AltO;
  e_add_txtstr(4, 2, "Directories:", o);
  e_add_txtstr(35, 13, "Wastebasket:", o);
  e_add_txtstr(4, 7, "Move/Copy:", o);
  e_add_txtstr(35, 8, "Remove:", o);
  e_add_txtstr(35, 2, "Sort Files by:", o);
  e_add_txtstr(4, 12, "Links on Files:", o);
  e_add_txtstr(4, 16, "On Open:", o);

  e_add_sswstr(5, 3, 12, AltF, 
               f->ed->flopt & FM_SHOW_HIDDEN_FILES ? 1 : 0, 
               "Show Hidden Files      ", o);
  e_add_sswstr(5, 4, 12, AltD, 
               f->ed->flopt & FM_SHOW_HIDDEN_DIRS ? 1 : 0, 
               "Show Hidden Directories", o);
  e_add_sswstr(5, 5, 2, AltK, 
               f->ed->flopt & FM_REKURSIVE_ACTIONS ? 1 : 0, 
               "ReKursive Actions      ", o);
  e_add_sswstr(5, 17, 0, AltC, 
               f->ed->flopt & FM_CLOSE_WINDOW ? 1 : 0, 
               "Close File Manager     ", o);

  e_add_sswstr(36, 6, 0, AltR, 
               f->ed->flopt & FM_REVERSE_ORDER ? 1 : 0, 
               "Reverse Order    ", o);

  e_add_pswstr(0, 36, 14, 0, AltP, 0, "Prompt for Delete", o);
  e_add_pswstr(0, 36, 15, 10, AltE, 0, "Delete at Exit   ", o);
  e_add_pswstr(0, 36, 16, 8, AltL, f->ed->flopt & FM_PROMPT_DELETE ? 0 :
               (f->ed->flopt & FM_DELETE_AT_EXIT ? 1 : 2), "Don't DeLete     ", o);
  e_add_pswstr(1, 36, 3, 0, AltN, 0, "Name             ", o);
  e_add_pswstr(1, 36, 4, 1, AltI, 0, "TIme             ", o);
  e_add_pswstr(1, 36, 5, 0, AltB, f->ed->flopt & FM_SORT_NAME ? 1 :
               (f->ed->flopt & FM_SORT_TIME ? 2 : 0), "Bytes            ", o);
  e_add_pswstr(2, 5, 8, 12, AltQ, 0, "Prompt for eQual Files ", o);
  e_add_pswstr(2, 5, 9, 1, AltV, 0, "OVerwrite equal Files  ", o);
  e_add_pswstr(2, 5, 10, 4, AltT, f->ed->flopt & FM_MOVE_PROMPT ? 0 :
               (f->ed->flopt & FM_MOVE_OVERWRITE ? 1 : 2), "Don'T overwrite        ", o);
  e_add_pswstr(3, 5, 13, 4, AltH, 0, "Try Hardlink           ", o);
  e_add_pswstr(3, 5, 14, 7, AltS, 
               f->ed->flopt & FM_TRY_HARDLINK ? 1 : 0,
               "Always Symbolic Link   ", o);
  e_add_pswstr(4, 36, 9, 5, AltW, 0, "into Wastebasket ", o);
  e_add_pswstr(4, 36, 10, 0, AltA, 0, "Absolute (Prompt)", o);
  e_add_pswstr(4, 36, 11, 6, AltM, f->ed->flopt & FM_REMOVE_INTO_WB ? 0 :
               (f->ed->flopt & FM_REMOVE_PROMPT ? 1 : 2), "No ProMpt        ", o);
  e_add_bttstr(16, 19, 1, AltO, " Ok ", NULL, o);
  e_add_bttstr(38, 19, -1, WPE_ESC, "Cancel", NULL, o);

  ret = e_opt_kst(o);
  if(ret != WPE_ESC)
  {
    f->ed->flopt = o->sstr[0]->num +
      (o->sstr[1]->num << 1) +
      (o->sstr[2]->num ? FM_REKURSIVE_ACTIONS : 0) +
      (o->sstr[3]->num ? FM_CLOSE_WINDOW : 0) +
      (o->sstr[4]->num ? FM_REVERSE_ORDER : 0) +
      (o->pstr[0]->num ? (o->pstr[0]->num == 1 ? 4 : 0) : 8) +
      (o->pstr[2]->num ? (o->pstr[2]->num == 1 ? 16 : 0) : 32) +
      (o->pstr[4]->num ? (o->pstr[4]->num == 1 ? 128 : 0) : 64) +
      (o->pstr[1]->num ? (o->pstr[1]->num == 1 ? 01000 : 02000) : 0) +
      (o->pstr[3]->num ? FM_TRY_HARDLINK : 0);
  }

  freeostr(o);
  return(0);
}

int WpeDirDelOptions(FENSTER * f)
{
  int             ret;
  W_OPTSTR       *o = e_init_opt_kst(f);

  if(o == NULL)
    return(1);

  o->xa = 19;
  o->ya = 11;
  o->xe = 53;
  o->ye = 19;
  o->bgsw = AltO;
  o->name = "Message";
  o->crsw = AltO;
  e_add_txtstr(4, 2, "Delete Directory:", o);
  e_add_pswstr(0, 5, 3, 0, AltD, 0, "Delete without Prompt", o);
  e_add_pswstr(0, 5, 4, 0, AltP, 1, "Prompt for Files     ", o);
  e_add_bttstr(7, 6, 1, AltO, " Ok ", NULL, o);
  e_add_bttstr(22, 6, -1, WPE_ESC, "Cancel", NULL, o);

  ret = e_opt_kst(o);

  ret = (ret == WPE_ESC) ? -1 : o->pstr[0]->num;

  freeostr(o);
  return(ret);
}

/* The key names of File > Shell and of the file manager's Execute. */
#define E_SHELL_PLAN_NAME   "shell"
#define E_EXECUTE_PLAN_NAME "execute"
#define E_EXECUTE_SOURCE    "the file manager's file"
#define E_EXECUTE_HERE      "."

/**
 * e_shell_plan - The plan of File > Shell: the user's own shell, in the
 * editor's folder.
 * Return: the judged plan (the caller frees it), or NULL out of memory.
 */
static WpeStartPlan *e_shell_plan(void)
{
  WpeStartPlan *plan = wpe_startplan_new(WPE_START_SHELL, E_SHELL_PLAN_NAME);

  if (!plan)
    return(NULL);
  wpe_startplan_set_cwd(plan, E_EXECUTE_HERE);
  wpe_startplan_word(plan, user_shell, WPE_WORD_PROGRAM, WPE_FROM_USER, NULL);
  wpe_startplan_judge(plan);
  return(plan);
}

/**
 * e_execute_plan - The plan of Execute in the file manager.
 * @name: the file's name, as the user picked or typed it.
 *
 * The file runs as a program of its own, "./<name>" (an absolute name as
 * typed), with no shell between:
 * a file named "a';touch x;'.c" runs that file (or fails to), and nothing
 * else.  The user chose it, so it starts without a question; the box would
 * say only that it runs the folder's own program.
 * Return: the judged plan (the caller frees it), or NULL when the name
 * does not fit or out of memory.
 */
static WpeStartPlan *e_execute_plan(const char *name)
{
  WpeStartPlan *plan = wpe_startplan_new(WPE_START_SHELL, E_EXECUTE_PLAN_NAME);
  char path[WPE_PATH_SIZE];

  if (!plan)
    return(NULL);
  if (wpe_startplan_operand_in(path, sizeof path, E_EXECUTE_HERE, name))
  {
    wpe_startplan_free(plan);
    return(NULL);
  }
  wpe_startplan_set_cwd(plan, E_EXECUTE_HERE);
  wpe_startplan_word(plan, path, WPE_WORD_OPERAND, WPE_FROM_USER, E_EXECUTE_SOURCE);
  wpe_startplan_path(plan, path, WPE_PATH_INPUT, WPE_FROM_USER, E_EXECUTE_SOURCE, NULL);
  plan->honest = 1;
  wpe_startplan_judge(plan);
  return(plan);
}

/**
 * e_execute_file - Execute the file the file manager names.
 * @name: its name.
 * Return: the command's wait status, or -1 when it could not be started.
 */
static int e_execute_file(const char *name)
{
  WpeStartPlan *plan = e_execute_plan(name);
  int ret = -1;

  if (plan)
    ret = (*e_u_system)(plan);
  wpe_startplan_free(plan);
  return(ret);
}

int WpeShell(FENSTER * f)
{
  PIC            *outp = NULL;
  WpeStartPlan   *plan;
  int             g[4];

  if (!WpeIsXwin())
  {
    outp = wpe_box_command_view(f->fb->ws);
    fk_locate(0, 0);
    fk_cursor(1);
#if  MOUSE
    g[0] = 2;
    fk_mouse(g);
#endif
    (*e_u_s_sys_ini) ();
  }
  if ((plan = e_shell_plan()) != NULL)
    (*e_u_system) (plan);
  wpe_startplan_free(plan);
  if(!WpeIsXwin())
  {
    (*e_u_s_sys_end) ();
    e_close_view(outp, 1);
    fk_cursor(0);
#if  MOUSE
    g[0] = 1;
    fk_mouse(g);
#endif
  }
  return(0);
}

/*   print file */
#ifndef NOPRINTER
/* The longest the print command may take to hand the file over. */
#define E_PRINT_MS      60000L
#define E_PRINT_OUT_MAX 256      /* what it says, read and dropped */
#define E_PRINT_WHAT    "the print command"
/* What e_print_run answers. */
#define E_PRINT_FAILED  0
#define E_PRINT_DONE    1
#define E_PRINT_STOPPED 2
/* The user's print command as shell text, run in the folder given as $1 on
   the file given as $2: the editor's own words never enter the text. */
#define E_PRINT_SCRIPT_FMT "cd \"$1\" && %s \"$2\""

/* The word of the print command line that holds the print command. */
#define E_PRINT_SCRIPT_WORD 2

/**
 * e_print_plan - The plan of a print, each word labelled by whose it is.
 * @argv: the print command line; @cmd: the print command in force.
 *
 * The shell and its arguments are the editor's; the print command is the
 * user's own, or the folder's when a start-folder xwperc named it.  A
 * folder's print command reaches here only after the print question was
 * answered with Run it (e_print_approve), and that answer is the plan's.
 * Return: the plan (the caller frees it), or NULL out of memory.
 */
static WpeStartPlan *e_print_plan(char *const argv[], const char *cmd)
{
 WpeStartPlan *plan = wpe_startplan_fixed(WPE_START_PRINT, WPE_STARTCMD_KEY_PRINT, argv);
 int from = WPE_FROM_USER;

 if (!plan)
  return(NULL);
 if (e_opt_start_folder() && !wpe_startcmd_is_own(WPE_STARTCMD_KEY_PRINT, cmd))
  from = WPE_FROM_FOLDER;
 wpe_startplan_relabel(plan, E_PRINT_SCRIPT_WORD, WPE_WORD_TEXT, from);
 if (from == WPE_FROM_FOLDER)
  wpe_startplan_answered(plan, WPE_PLAN_RUN);
 return(plan);
}

/**
 * e_print_run - Run the user's print command on a file.
 * @dir: where the file is; @cmd: the print command from the options, shell
 * text as the user wrote it; @file: the file's name.
 *
 * The command is the user's own setting, so it stays shell text; the file's
 * name goes to it as an argument, so a name with a space or a ';' prints
 * that file and nothing else.  The editor goes on serving its loop while the
 * command hands the file over.
 * Esc ends the wait: the file is then not printed and the status row says
 * the wait was stopped, which is not a command that failed.
 * Return: E_PRINT_DONE when the command ended with status 0,
 * E_PRINT_STOPPED when the user pressed Esc, else E_PRINT_FAILED.
 */
static int e_print_run(const char *dir, const char *cmd, const char *file)
{
 char out[E_PRINT_OUT_MAX];
 char *script, *argv[7];
 size_t size = strlen(E_PRINT_SCRIPT_FMT) + strlen(cmd) + 1;
 WpeStartPlan *plan;
 int status = 0, ran;

 if (!(script = MALLOC(size)))
  return(E_PRINT_FAILED);
 snprintf(script, size, E_PRINT_SCRIPT_FMT, cmd);
 argv[0] = WPE_STARTPLAN_SHELL;
 argv[1] = "-c";
 argv[2] = script;
 argv[3] = "sh";               /* $0 */
 argv[4] = (char *)dir;        /* $1 */
 argv[5] = (char *)file;       /* $2 */
 argv[6] = NULL;
 plan = e_print_plan(argv, cmd);
 ran = wpe_startplan_capture(plan, out, sizeof out, E_PRINT_MS, &status, E_PRINT_WHAT);
 wpe_startplan_free(plan);
 FREE(script);
 if (ran == WPE_CAPTURE_CANCELLED)
  return(E_PRINT_STOPPED);
 return(wpe_capture_succeeded(ran, status) ? E_PRINT_DONE : E_PRINT_FAILED);
}

/* What the question calls the print command. */
#define E_PRINT_WHAT_ASKED "print command"

/**
 * e_print_approve - Ask before the print command a start-folder xwperc names runs.
 * @f: the window being printed.
 *
 * Printing hands the file to a shell command, so a cloned folder's xwperc
 * could run anything at the user's first print; it is shown first unless
 * it is his own, the default, or answered for in this folder.  "Use mine"
 * puts his own command in force.
 * Return: 0 to print with f->ed->print_cmd, -1 to print nothing.
 */
static int e_print_approve(FENSTER *f)
{
 ECNT *cn = f->ed;
 char *own = WpeStrdup(e_opt_own_print_cmd(cn));
 E_STARTCMD c;
 int verdict;

 c.folder = e_opt_start_folder();
 c.source = E_STARTCMD_XWPERC;
 c.who = E_STARTCMD_XWPERC_WHO;
 c.key = WPE_STARTCMD_KEY_PRINT;
 c.what = E_PRINT_WHAT_ASKED;
 c.text = cn->print_cmd;
 c.own = own;
 verdict = e_startcmd_approve(f, &c);
 if (verdict == WPE_STARTCMD_USE_OWN)
 {
  WpeFree(cn->print_cmd);
  cn->print_cmd = own;
  own = NULL;
 }
 if (own)
  WpeFree(own);
 if (verdict == WPE_STARTCMD_CANCEL)
  return(-1);
 if (strcmp(cn->print_cmd, "") == 0)
 {
  e_error(e_msg[ERR_NOPRINT], 0, f->fb);
  return(-1);
 }
 return(0);
}

/**
 * WpePrintMakeCopy - Write the copy of the window the print command reads.
 * @f: the text window to print.
 * Return: 0 when the copy is in the temp folder, -1 when it is not (the
 * user has been told, and nothing is printed).
 *
 * The copy is written as autosave writes: the file on disk, the window's
 * modified mark and its NUL question are not touched.  A read-only window
 * is printed like any other.
 */
static int WpePrintMakeCopy(FENSTER *f)
{
 WpeWriteOutcome o;
 char            path[WPE_PATH_SIZE];
 int             rc;

 if (wpe_run_path(path, sizeof path, f->datnam) != 0)
  return(-1);
 rc = wpe_write_range(f, path, 0, 0, E_BUFFER_ROW_END(e_window_text(f)), e_window_text(f)->mxlines - 1, 0, &o);
 if (rc != 0)
  wpe_write_say(f, &o, WPE_WRITE_THEN_NO_PRINT);
 return(rc);
}

/**
 * e_print_hand_over - Give the copy of the window to the print command, then
 * remove the copy.
 * @f: the window that was printed; its copy is in the editor's temporary
 * folder.
 *
 * The user sees an error box when the print command is not installed or the
 * copy cannot be removed.
 */
static void e_print_hand_over(FENSTER *f)
{
 char dir[WPE_PATH_SIZE], copy[WPE_PATH_SIZE];

 if (wpe_run_dir(dir, sizeof dir) != 0 || wpe_run_path(copy, sizeof copy, f->datnam) != 0)
  return;
 if (e_print_run(dir, f->ed->print_cmd, f->datnam) == E_PRINT_FAILED)
  e_error(e_msg[ERR_NOTINSTALL], 0, f->fb);
 if (remove(copy))
  e_error(e_msg[ERR_DELFILE], 0, f->ed->fb);
}

int WpePrintFile(FENSTER *f)
{
 char           *str;
 size_t          size;
 int             c;

 /* Print acts on the window the user is looking at, or says why not: it used
    to reach down to the first text window and print a file the user could
    not see, without even bringing it to the front.  Printing only reads the
    text, so a window the user cannot change is still printable. */
 f = e_action_text_window(f, "Print");
 if (f == NULL)
   return(0);

 if (strcmp(f->ed->print_cmd, "") == 0)
 {
  return(e_error(e_msg[ERR_NOPRINT], 0, f->fb));
 }
 size = strlen(f->datnam) + 32;
 if ((str = MALLOC(size)) == NULL)
  e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

 snprintf(str, size, "File: %s\nDo you want to print it?", f->datnam);
 c = e_message(1, str, f);
 FREE(str);
 if (c != 'Y')
  return(0);
 if (e_print_approve(f))
  return(0);

 if (WpePrintMakeCopy(f) != 0)
  return(0);

 e_print_hand_over(f);
 return(0);
}
#else
int WpePrintFile(FENSTER * f)
{
  return(e_error(e_msg[ERR_NOPRINT], 0, f->fb));
}
#endif

/**
 * WpeSearchFolder - The folder a Find in Files starts in, written with a
 * separator at its end, so the name of each file found is appended to it as
 * it is.
 * @dirct: the folder, absolute or relative to the working directory.
 * Return: the text on the heap, or NULL when out of memory.
 */
static char *WpeSearchFolder(FENSTER *f, const char *dirct)
{
  char           *cwd, *folder;
  size_t          cwdlen;

  if(*dirct == DIRC)
  {
    if(dirct[strlen(dirct) - 1] != DIRC)
      return(wpe_fmt_dup("%s%c", dirct, DIRC));
    return(wpe_fmt_dup("%s", dirct));
  }
  if((cwd = WpeGetCurrentDir(f->ed)) == NULL)
    return(NULL);
  cwdlen = strlen(cwd);
  if(cwdlen == 0 || cwd[cwdlen - 1] != DIRC)
    folder = wpe_fmt_dup("%s%c%s%c", cwd, DIRC, dirct, DIRC);
  else
    folder = wpe_fmt_dup("%s%s%c", cwd, dirct, DIRC);
  FREE(cwd);
  return(folder);
}

/* The sentence of the first row a Grep could not search (a line that needs
   too many steps or too much memory), empty when it met none.  The Grep
   dialog clears it before the search and says it after. */
#define GREP_REFUSAL_MAX 160
static char g_grep_refusal[GREP_REFUSAL_MAX];

/**
 * e_grep_note_refusal - Keep the sentence of the line that stopped the
 * search of a file, once for the whole Grep.
 * @fd: the Find text of the Grep.
 *
 * A file whose line the search refuses is left out of the list; the user is
 * told so, never left to think the file holds no occurrence.  A Find text
 * that does not compile at all refuses every file and is said once by
 * e_grep_say_bad_text, so it is not noted here.
 */
static void e_grep_note_refusal(const FIND *fd)
{
  WpeRowHit       hit;
  char            why[GREP_REFUSAL_MAX];
  const char     *said = wpe_rowfind_error();

  if(g_grep_refusal[0] != '\0' || said == NULL)
    return;
  WPE_FMT_SHOWN(why, "%s", said);
  if(wpe_rowfind_row(fd, (const unsigned char *)"", 0,
                     WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE, 0, 0, 0, &hit) < 0)
    return;
  WPE_FMT_SHOWN(g_grep_refusal, "%s", why);
}

struct dirfile *WpeSearchFiles(FENSTER *f, char *dirct, char *file, const FIND *fd,
                               struct dirfile *df)
{
  int             sw = fd->sw;
  struct dirfile *dd;
  char          **tname, *tp, *tmp, *tmp2;
  int             i, grep_rc;
  static int      rec = 0;

  if(rec > MAXREC)
    return(df);

  if((tmp2 = WpeSearchFolder(f, dirct)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

  /* assemble total path, dir + filename */
  if((tmp = wpe_fmt_dup("%s%s", tmp2, file)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

  /* initialise structure, only once */
  if(df == NULL)
  {
    if((df = MALLOC(sizeof(struct dirfile))) == NULL)
      e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

    df->anz = 0;
    if((df->name = MALLOC(sizeof(char *))) == NULL)
      e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);
  }

  /* search all matching file */
  dd = e_find_files(tmp, 0, NULL);

  /* if we found something */
  if(dd && dd->anz > 0)
  {

    /* file find */
    if(!(sw & 1024))
    {
      for(i = 0; i < dd->anz; i++)
      {
        if(e_work_stop())
          break;
        if((tp = wpe_fmt_dup("%s%s", tmp2, dd->name[i])) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

        df->anz++;

        if((tname = REALLOC(df->name, df->anz * sizeof(char *))) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

        df->name = tname;
        df->name[df->anz - 1] = tp;
      }
    }
    /* file grep */
    else
    {
      for(i = 0; i < dd->anz; i++)
      {
        if(e_work_stop())
          break;
        if((tp = wpe_fmt_dup("%s%s", tmp2, dd->name[i])) == NULL)
          e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

        grep_rc = WpeGrepFile(tp, fd);
        if(grep_rc < 0)
          e_grep_note_refusal(fd);
        if(grep_rc > 0)
        {
          df->anz++;
          if((tname = REALLOC(df->name, df->anz * sizeof(char *))) == NULL)
            e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

          df->name = tname;
          df->name[df->anz - 1] = tp;
        }
        else
          FREE(tp);
      }
    }
  }

  freedf(dd);
  FREE(tmp2);
  FREE(tmp);

  /* whether recursive action */
  if(!(sw & 512))
    return(df);

  if((tmp = wpe_path_join_dup(dirct, SUDIR)) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, f->ed->fb);

  /* find directories */
  dd = e_find_dir(tmp, 0);

  FREE(tmp);

  if(!dd)
    return(df);

  rec++;
  for(i = 0; i < dd->anz; i++)
  {
    if(e_work_stop())
      break;
    if((tmp = wpe_path_join_dup(dirct, dd->name[i])) == NULL)
    {
      e_error(e_msg[ERR_LOWMEM], 0, f->ed->fb);
      rec--;
      freedf(dd);
      return(df);
    }

    df = WpeSearchFiles(f, tmp, file, fd, df);
    FREE(tmp);
  }

  freedf(dd);
  rec--;
  return(df);

}


/**
 * e_grep_say_bad_text - Tell the user why a Grep may have listed too few
 * files: its Find text is a regular expression that does not compile, or a
 * line of a file needed too many steps or too much memory and the file was
 * left out.
 *
 * An empty list and a mistyped expression then do not look alike, and a
 * file the search could not read through is not taken for a file with no
 * occurrence.
 */
static void e_grep_say_bad_text(FENSTER *f, const FIND *fd)
{
  WpeRowHit       hit;

  if(wpe_rowfind_row(fd, (const unsigned char *)"", 0,
                     WPE_ROW_STARTS_LINE | WPE_ROW_ENDS_LINE, 0, 0, 0, &hit) < 0)
  {
    e_message(0, (char *)wpe_rowfind_error(), f);
    return;
  }
  if(g_grep_refusal[0] != '\0')
    e_message(0, g_grep_refusal, f);
}

int WpeGrepWindow(FENSTER * f)
{
  FIND           *fd = &(f->ed->fd);
  int             ret;
  char            strTemp[80];
  W_OPTSTR       *o = e_init_opt_kst(f);

  if(!o)
    return(-1);
  if(e_blck_dup(strTemp, f))
    strcpy(fd->search, strTemp);
  o->xa = 7;
  o->ya = 3;
  o->xe = 63;
  o->ye = 19;
  o->bgsw = 0;
  o->name = "Grep";
  o->crsw = AltO;
  e_add_txtstr(4, 4, "Options:", o);
  e_add_wrstr(4, 2, 18, 2, 35, E_FIND_TEXT_MAX, 0, AltT, "Text to Find:", fd->search, &f->ed->sdf, o);
  e_add_wrstr(4, 10, 17, 10, 36, WPE_PATH_FIELD_MAX, 0, AltF, "File:", fd->file, &f->ed->fdf, o);
  e_add_wrstr(4, 12, 17, 12, 36, WPE_PATH_FIELD_MAX, 0, AltD, "Directory:", fd->dirct, &f->ed->ddf, o);
  e_add_sswstr(5, 5, 0, AltC, fd->sw & 128 ? 1 : 0, "Case sensitive    ", o);
  e_add_sswstr(5, 6, 0, AltW, fd->sw & 64 ? 1 : 0, "Whole words only  ", o);
  e_add_sswstr(5, 7, 0, AltR, fd->sw & 32 ? 1 : 0, "Regular expression", o);
  e_add_sswstr(5, 8, 0, AltS, 0, "Search Recursive  ", o);
  e_add_bttstr(16, 14, 1, AltO, " Ok ", NULL, o);
  e_add_bttstr(34, 14, -1, WPE_ESC, "Cancel", NULL, o);
  ret = e_opt_kst(o);
  if(ret != WPE_ESC && (e_opt_field_take(o, 0, fd->search, sizeof fd->search) != 0 ||
                        e_opt_field_take(o, 1, fd->file, sizeof fd->file) != 0))
    ret = WPE_ESC;
  if(ret != WPE_ESC)
  {
    fd->sw = 1024 + (o->sstr[0]->num << 7) + (o->sstr[1]->num << 6) +
      (o->sstr[2]->num << 5) + (o->sstr[3]->num << 9);
    wpe_rowfind_forget_resume();
    if (fd->dirct)
    {
     WpeFree(fd->dirct);
    }
    fd->dirct = WpeStrdup(o->wstr[2]->txt);
  }
  freeostr(o);
  if(ret != WPE_ESC)
  {
    g_grep_refusal[0] = '\0';
    ret = e_data_first(WPE_LISTKIND_GREP, f->ed, fd->dirct);
    e_grep_say_bad_text(f, fd);
  }
  return(ret);
}


int WpeFindWindow(FENSTER * f)
{
  FIND           *fd = &(f->ed->fd);
  int             ret;
  W_OPTSTR       *o = e_init_opt_kst(f);

  if(!o)
    return(-1);
  o->xa = 7;
  o->ya = 3;
  o->xe = 61;
  o->ye = 14;
  o->bgsw = 0;
  o->name = "Find File";
  o->crsw = AltO;
  e_add_txtstr(4, 6, "Options:", o);
  e_add_wrstr(4, 2, 15, 2, 36, WPE_PATH_FIELD_MAX, 0, AltF, "File:", fd->file, &f->ed->fdf, o);
  e_add_wrstr(4, 4, 15, 4, 36, WPE_PATH_FIELD_MAX, 0, AltD, "Directory:", fd->dirct, &f->ed->ddf, o);
  e_add_sswstr(5, 7, 0, AltS, 1, "Search Recursive  ", o);
  e_add_bttstr(13, 9, 1, AltO, " Ok ", NULL, o);
  e_add_bttstr(33, 9, -1, WPE_ESC, "Cancel", NULL, o);
  ret = e_opt_kst(o);
  if(ret != WPE_ESC && e_opt_field_take(o, 0, fd->file, sizeof fd->file) != 0)
    ret = WPE_ESC;
  if(ret != WPE_ESC)
  {
    fd->sw = (o->sstr[0]->num << 9);
    if (fd->dirct)
    {
     WpeFree(fd->dirct);
    }
    fd->dirct = WpeStrdup(o->wstr[1]->txt);
  }
  freeostr(o);
  if(ret != WPE_ESC)
    ret = e_data_first(WPE_LISTKIND_FOUND, f->ed, fd->dirct);
  return(ret);
}






















/* The longest the manual page program may take to write a page. */
#define E_MAN_MS        30000L
#define E_MAN_WORD_MAX  80       /* the page's name, with its end */
#define E_MAN_SECT_MAX  10       /* the section's name, with its end */
#define E_MAN_WHAT      "the manual page"
/* What e_man_run answers. */
#define E_MAN_WRITTEN   0
#define E_MAN_STOPPED   1

/**
 * e_man_split - Take the page's name and its section out of a word such as
 * "printf(3)".
 * @str: what the user asked help for; @hstr, @hsize: receive the name;
 * @nstr, @nsize: receive the section, empty when there is none.
 *
 * A word longer than the room is cut: help on any text the user selects
 * must not write past the end of the editor's own buffers.
 */
static void e_man_split(const char *str, char *hstr, size_t hsize,
                        char *nstr, size_t nsize)
{
  size_t i = 0, h = 0, j = 0;

  for(; str[i] && str[i] != '(' && str[i] != ')'; i++)
    if(h + 1 < hsize)
      hstr[h++] = str[i];
  hstr[h] = '\0';
  /* The whole section is cleared, not only its first byte: the caller tests
     its second byte to decide whether to ask again with a shorter section,
     and a word with no section must read as one. */
  memset(nstr, 0, nsize);
  if(str[i] != '(')
    return;
  for(++i; str[i] && str[i] != ')' && str[i] != '('; i++)
    if(j + 1 < nsize)
      nstr[j++] = str[i];
  nstr[j] = '\0';
  /* Some SEE ALSO's are list as "foobar(3X)" but are in section 3 not 3X.
     This is a quick hack to fix the problem.  -- Dennis */
  if(isdigit((unsigned char)nstr[0]))
    nstr[1] = '\0';
}

/**
 * e_man_outfile - The file in the editor's temp folder the page is written
 * into, named after what the user asked for.
 * @tstr, @size: receive the path; @str: the word.
 *
 * A '/' in the word becomes '_', so the page can never be written outside
 * the temp folder, and a word longer than a file name is cut (the name is
 * only a label for the page).  A temp folder too long to hold the file is
 * refused, never cut: the page would be written to another folder.
 * Return: 0, or -1 with @tstr empty when the path does not fit.
 */
static int e_man_outfile(char *tstr, size_t size, const char *str)
{
  char name[WPE_NAME_SIZE];
  size_t n;

  for(n = 0; *str && n + 1 < sizeof name; str++, n++)
    name[n] = (*str == '/') ? '_' : *str;
  name[n] = '\0';
  return(wpe_run_path(tstr, size, name));
}

/**
 * e_man_run_plan - Run man's command line through its start plan.
 * @argv: man's command line; @tstr: the file the page goes to; @status:
 * receives its status.
 * Return: as wpe_startplan_run_to_file.
 */
static int e_man_run_plan(char *const argv[], const char *tstr, int *status)
{
 WpeStartPlan *plan = wpe_startplan_fixed(WPE_START_MAN, E_MAN_WHAT, argv);
 int ran;

 *status = 0;
 ran = wpe_startplan_run_to_file(plan, tstr, E_MAN_MS, status, E_MAN_WHAT);
 wpe_startplan_free(plan);
 return(ran);
}

/**
 * e_man_run - Write the manual page into @tstr.
 * @nstr: the section, or ""; @hstr: the page's name; @tstr: the file.
 *
 * `man` gets the name as an argument, so no word the user selected is read
 * as shell text, and the editor serves its loop while the page is made.  A
 * name that could be taken for an option, or a program that fails or hangs,
 * leaves the file empty, which the caller shows as "No manual entry".  Esc
 * ends the wait instead: the user chose not to wait, which says nothing
 * about the page, so the caller shows no window.
 * Return: E_MAN_STOPPED when the user pressed Esc, else E_MAN_WRITTEN.
 */
static int e_man_run(const char *nstr, const char *hstr, const char *tstr)
{
  char *argv[6];
  int n = 0, status, ran;
  FILE *fp;

  if(hstr[0] != '-')
  {
    argv[n++] = "man";
    /* "man <section> <name>" is the form every man accepts; the "-s" form
       is man-db's and OpenBSD's, and FreeBSD's and macOS's man refuse it. */
    if(nstr[0])
      argv[n++] = (char *)nstr;
    argv[n++] = (char *)hstr;
    argv[n] = NULL;
    ran = e_man_run_plan(argv, tstr, &status);
    if(ran == WPE_CAPTURE_CANCELLED)
      return(E_MAN_STOPPED);
    if(ran == WPE_CAPTURE_ENDED)
      return(E_MAN_WRITTEN);
  }
  if((fp = fopen(tstr, "w")))
    fclose(fp);
  return(E_MAN_WRITTEN);
}

/**
 * e_man_give_up - Leave Help on a word after the user pressed Esc.
 * @tstr: the page's file, partly written or empty.
 *
 * Takes the file away and gives the pointer its shape back, so the editor
 * is as it was before the user asked.
 */
static void e_man_give_up(const char *tstr)
{
  chmod(tstr, 0600);
  remove(tstr);
  WpeMouseRestoreShape();
}

/**
 * e_man_page_shown - Raise the manual page of this word when it is open.
 * @cn: the editor; @word: what the user asked for, as given.
 * Return: 1 when the page was open and is now in front, else 0.
 *
 * What the user gets: asking for the same word twice shows the page that is
 * there and does not run man again.  The page is found by being a manual page
 * of that word, so a file of the user's that happens to carry the word's name
 * is never shown in its place.
 */
static int e_man_page_shown(ECNT *cn, const char *word)
{
  WpeWindowAsk ask;
  FENSTER *shown;

  memset(&ask, 0, sizeof ask);
  ask.pane = WPE_PANE_MANPAGE;
  ask.name = word;
  shown = e_window_find(cn, &ask);
  if(shown == NULL)
    return(0);
  e_window_raise(cn, shown);
  return(1);
}

int e_ed_man(char *str, FENSTER * f)
{
  char            tstr[WPE_PATH_SIZE], msg[WPE_PATH_MSG_MAX];
  char            cc, hstr[E_MAN_WORD_MAX], nstr[E_MAN_SECT_MAX];
  int             bg, i, j = 0;
  FENSTER        *page;
  BUFFER         *b;
  ECNT           *cn = f->ed;

  if(!str)
    return(0);
  while(isspace(*str++));
  if(!*--str)
    return(0);
  if(e_man_page_shown(cn, str))
    return(0);
  WpeMouseChangeShape(WpeWorkingShape);
  if(e_man_outfile(tstr, sizeof tstr, str) != 0)
  {
    wpe_path_say_too_long(msg, sizeof msg, "temporary folder");
    e_error(msg, 0, f->fb);
    WpeMouseRestoreShape();
    return(0);
  }
  e_man_split(str, hstr, sizeof hstr, nstr, sizeof nstr);

  while(1)
  {
    if(e_man_run(nstr, hstr, tstr) == E_MAN_STOPPED)
    {
      e_man_give_up(tstr);
      return(0);
    }
    chmod(tstr, 0400);
    page = e_window_view_open(cn, WPE_PANE_MANPAGE, str, tstr);
    if(page == NULL)
    {
      e_man_give_up(tstr);       /* no page window: the user's window is untouched */
      return(0);
    }
    b = e_window_text(page);       /* a man page is a closed view whoever runs it */
    if(b->mxlines > 1 || !nstr[1])
    {
      f = page;
      break;
    }
    nstr[1] = '\0';
    chmod(tstr, 0600);
    remove(tstr);
    (void)e_window_close(page);    /* the empty page is gone: only cn and nstr are used again */
  }
  if(b->mxlines == 1 && wpe_row_len(b, 0) == 0)
  {
    e_ins_nchar(e_window_text(f), e_window_screen(f), "No manual entry for ", 0, 0, 20);
    e_ins_nchar(e_window_text(f), e_window_screen(f), hstr, b->b.x, b->b.y, strlen(hstr));
    e_ins_nchar(e_window_text(f), e_window_screen(f), ".", b->b.x, b->b.y, 1);
  }
  for(i = 0; i < b->mxlines; i++)
    if(b->mxlines > 1 && wpe_row_len(b, i) == 0 && (i == 0 || wpe_row_len(b, i - 1) == 0))
    {
      e_buffer_delete_lines(b, i, 1, E_BUFFER_STEP_NEW);
      i--;
    }
  for(bg = 0; bg < wpe_row_len(b, 0) && isspace(wpe_row_byte(b, 0, bg)); bg++);
  if(bg == wpe_row_len(b, 0))
    bg = 0;
  for(i = 0;
      i < b->mxlines &&
      WpeStrnccmp(wpe_row_text(b, i, bg), "\017SEE\005 \017ALSO\005", 12) &&
      WpeStrnccmp(wpe_row_text(b, i, bg), "SEE ALSO", 8);
      i++);
  if(i < b->mxlines)
    for(bg = 0, i++; i < b->mxlines && wpe_row_len(b, i) > 0 && bg >= 0; i++)
    {
      bg = 0;
      while(wpe_row_byte(b, i, bg) > 0)
      {
        for(; isspace(wpe_row_byte(b, i, bg)); bg++);
        if(wpe_row_byte(b, i, bg) <= 0)
          continue;
        for(j = bg + 1;
            wpe_row_byte(b, i, j) > 0 && wpe_row_byte(b, i, j) != ',' && wpe_row_byte(b, i, j) != '.' &&
            wpe_row_byte(b, i, j) != ' ' && wpe_row_byte(b, i, j) != '(';
            j++);
        if(wpe_row_byte(b, i, j) != '(')
        {
          bg = -1;
          break;
        }
        if(wpe_row_byte(b, i, j - 1) == 5)
          e_del_nchar(b, e_window_screen(f), j - 1, i, 1);
        for(j++; wpe_row_byte(b, i, j) > 0 && wpe_row_byte(b, i, j) != ',' && wpe_row_byte(b, i, j) != '.';
            j++);
        if(wpe_row_byte(b, i, bg) == 15)
          (void)e_buffer_row_set_byte(b, i, bg, HFB);
        else
        {
          cc = HFB;
          e_ins_nchar(b, e_window_screen(f), &cc, bg, i, 1);
          j++;
        }
        cc = HED;
        e_ins_nchar(b, e_window_screen(f), &cc, j, i, 1);
        j++;
        if(wpe_row_byte(b, i, j) > 0)
          j++;
        bg = j;
      }
    }
  e_buffer_cursor_set(b, 0, 0);
  chmod(tstr, 0600);
  remove(tstr);
  WpeMouseRestoreShape();
  e_schirm(f, 1);
  return(0);
}

int e_funct(FENSTER * f)
{
 char            str[E_ARG_FIELD_MAX + 1];

 if (f->ed->hdf && f->ed->hdf->anz > 0)
  snprintf(str, sizeof str, "%s", f->ed->hdf->name[0]);
 else
  str[0] = '\0';
 if (e_add_arguments(str, sizeof str, "Function", f, 0, AltF, &f->ed->hdf))
 {
  f->ed->hdf = e_add_df(str, f->ed->hdf);
  e_ed_man(str, f);
 }
 return(0);
}

struct dirfile *e_make_funct(char *man)
{
 struct dirfile *df = NULL, *dout = MALLOC(sizeof(struct dirfile));
 char sustr[WPE_PATH_SIZE];
 char *subpath, *manpath;
 int ret = 0, n, i = 0, j, k, l = 0;

 manpath = NULL;
 WpeMouseChangeShape(WpeWorkingShape);
 dout->anz = 0;
 dout->name = NULL;
 if (getenv("MANPATH"))
  manpath = strdup(getenv("MANPATH"));
 if ((!manpath) || (manpath[0] == '\0'))
 {
  manpath = strdup("/usr/man:/usr/share/man:/usr/X11R6/man:/usr/local/man");
 }
 while (manpath[i])
 {
  subpath = manpath + i;
  for (n = 0; (manpath[i]) && (manpath[i] != PTHD); i++, n++);
  if (manpath[i] == PTHD)
  {
   manpath[i] = '\0';
   i++;
  }
  if (wpe_man_pattern(sustr, sizeof sustr, subpath, man))
   continue;
  df = e_find_files(sustr, 0, NULL);
  if (!df->anz)
  {
   freedf(df);
   continue;
  }
  for (j = 0; j < df->anz; j++)
  {
   k = strlen(df->name[j]) - 1;

   /* If the file is gzipped strip the .gz ending. */
   if ((k > 2) && (strcmp(df->name[j] + k - 2, ".gz") == 0))
   {
    k -= 3;
    *(df->name[j] + k + 1) = '\0';
   }
   else if ((k > 3) && (strcmp(df->name[j] + k - 3, ".bz2") == 0))
   {
    k -= 4;
    *(df->name[j] + k + 1) = '\0';
   }
   else if ((k > 1) && (strcmp(df->name[j] + k - 1, ".Z") == 0))
   {
    k -= 2;
    *(df->name[j] + k + 1) = '\0';
   }

   for (k = strlen(df->name[j]) - 1; k >= 0 && *(df->name[j] + k) != '.'; k--)
    ;
   if (k >= 0 /**(df->name[j]+k)*/ )
   {
    df->name[j] = REALLOC(df->name[j],
      (l = strlen(df->name[j]) + 2) * sizeof(char));
    *(df->name[j] + k) = '(';
    *(df->name[j] + l - 2) = ')';
    *(df->name[j] + l - 1) = '\0';
   }
  }
  if (!dout->name)
   dout->name = MALLOC(df->anz * sizeof(char *));
  else
   dout->name = REALLOC(dout->name, (df->anz + dout->anz) * sizeof(char *));
  for (j = 0; j < df->anz; j++)
  {
   for (k = 0; k < dout->anz; k++)
   {
    if (!(ret = strcmp(df->name[j], dout->name[k])))
    {
     FREE(df->name[j]);
     break;
    }
    else if (ret < 0)
     break;
   }
   if (!ret && dout->anz)
    continue;
   for (l = dout->anz; l > k; l--)
    dout->name[l] = dout->name[l - 1];
   dout->name[k] = df->name[j];
   dout->anz++;
  }
  FREE(df->name);                /* its names are the list's now */
  FREE(df);
 }
 free(manpath);
 WpeMouseRestoreShape();
 return(dout);
}


#ifdef PROG
extern struct dirfile **e_p_df;
#endif

/* What the row says of a search the user stopped, and the room for it with the
   count of the keys dropped. */
#define E_SEARCH_STOPPED "Stopped: the list holds only what was found so far."

/** The titles of a search's list: whole, stopped by the user, and lacking a
 * folder or a link where nobody answered. */
enum { E_TITLE_WHOLE, E_TITLE_STOPPED, E_TITLE_INCOMPLETE, E_TITLES };
static char *const e_grep_titles[E_TITLES] = { "Grep", "Grep (stopped)", "Grep (incomplete)" };
static char *const e_find_titles[E_TITLES] = { "Find", "Find (stopped)", "Find (incomplete)" };

/**
 * e_data_search - Run the search a Grep or Find File list shows, as a work
 * the user can stop, and name the list for how it ended.
 * @f: the list's window; @cn: the editor; @titles: e_grep_titles or
 * e_find_titles; @nstr: the folder; @stopped: receives 1 when Esc stopped it.
 *
 * What the user gets: Esc ends a search of a big tree at once and the list
 * shows the files found so far.  The keys typed while it ran are dropped,
 * not replayed into a list the user had not seen.
 * Return: the files found, whole or so far.
 */
static struct dirfile *e_data_search(FENSTER *f, ECNT *cn, char *const titles[], char *nstr, int *stopped)
{
  WpeWork         work;
  struct dirfile *df;
  unsigned long   met = wpe_read_silent_met();

  f->datnam = titles[E_TITLE_WHOLE];
  e_work_begin(&work, titles[E_TITLE_WHOLE], WPE_WORK_DROPS_KEYS);
  df = WpeSearchFiles(f, nstr, cn->fd.file, &cn->fd, NULL);
  *stopped = e_work_end(&work);
  if(*stopped)
    f->datnam = titles[E_TITLE_STOPPED];
  else if(wpe_read_silent_met() != met)
    f->datnam = titles[E_TITLE_INCOMPLETE];
  return(df);
}

int e_data_first(int sw, ECNT *cn, char *nstr)
{
  extern char    *e_hlp_str[];
  extern WOPT    *gblst, *oblst;
  FENSTER        *f;
  int             i, j;
  struct dirfile *df = NULL;
  FLWND          *fw;
  WpeListKind     kind;
  int             stopped = 0, searched = 0;

  if(cn->mxedt >= MAXEDT)
  {
    e_error(e_msg[ERR_MAXWINS], 0, cn->fb);
    return(-1);
  }
  for(j = 1; j <= MAXEDT; j++)
  {
    for(i = 1; i <= cn->mxedt && cn->edt[i] != j; i++);
    if(i > cn->mxedt)
      break;
  }
  cn->curedt = j;
  (cn->mxedt)++;
  cn->edt[cn->mxedt] = j;
  e_window_stack_changed();      /* a window came to the front */

  if((f = (FENSTER *) MALLOC(sizeof(FENSTER))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  wpe_write_identity_forget(&f->file_id);
  wpe_write_copies_forget(&f->copies);
  wpe_write_window_state_forget(f);
  e_window_held_forget(f);   /* the kind's owner makes its block on first hold */
  if((fw = MALLOC(sizeof(FLWND))) == NULL)
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  fw->names = NULL;
  f->fb = cn->fb;
  cn->f[cn->mxedt] = f;
  e_list_window_geometry(f);
  f->winnum = cn->curedt;
  f->dtmd = DTMD_DATA;
  f->ins = 0;      /* the insert mode of text, which a list has none of: the kind is held below */
  f->save = 0;
  f->zoom = 0;
  f->placed_by_user = 0;
  f->ed = cn;
  f->c_sw = NULL;
  f->c_st = NULL;
  f->pic = NULL;
  f->fd.dirct = NULL;

  if(!nstr)
    f->dirct = NULL; /* how about a free up ??? */
  else
  {
    f->dirct = MALLOC(strlen(nstr) + 1);
    strcpy(f->dirct, nstr);
  }
  WpeMouseChangeShape(WpeWorkingShape);
  if(sw == WPE_LISTKIND_FUNCTIONS)
  {
    f->datnam = "Function-Index";
    df = e_make_funct(nstr);
  }
  else if(sw == WPE_LISTKIND_GREP)
  {
    searched = 1;
    df = e_data_search(f, cn, e_grep_titles, nstr, &stopped);
  }
  else if(sw == WPE_LISTKIND_FOUND)
  {
    searched = 1;
    df = e_data_search(f, cn, e_find_titles, nstr, &stopped);
  }
  else if(sw == WPE_LISTKIND_WINDOWS)
  {
    f->datnam = "Windows";
    df = e_make_win_list(f);
  }
#ifdef PROG
  else if(sw == WPE_LISTKIND_PROJECT_FILES)
  {
    f->datnam = WpeStrdup("Project");
    df = e_p_df[0];
  }
  else if(sw == WPE_LISTKIND_PROJECT_VARIABLES)
  {
    f->datnam = "Variables";
    df = e_p_df[1];
  }
  else if(sw == WPE_LISTKIND_PROJECT_INSTALL)
  {
    f->datnam = "Install";
    df = e_p_df[2];
  }
#endif
  f->hlp_str = e_hlp_str[16 + sw];
  if(sw < WPE_LISTKIND_PROJECT_FILES)
  {
    f->blst = gblst;
    f->nblst = 4;
  }
  else
  {
    f->blst = oblst;
    f->nblst = 5;
  }
  WpeMouseRestoreShape();
  /* The window holds these rows, and says which list they are: the kind
     travels with the payload instead of living in the insert mode, where a
     text command's guard used to read it as "insert control characters". */
  if(!e_window_hold_list(f, fw, (WpeListKind)sw))
    e_error(e_msg[ERR_LOWMEM], 1, cn->fb);
  fw->df = df;

  fw->mxa = f->a.x;
  fw->mxe = f->e.x;
  fw->mya = f->a.y;
  fw->mye = f->e.y;
  fw->xa = f->a.x + 3;
  fw->xe = f->e.x - 13;
  fw->ya = e_list_first_row(f);
  fw->ye = f->e.y - 1;
  fw->f = f;
  fw->ia = fw->nf = fw->nxfo = fw->nyfo = 0;
  fw->srcha = fw->ja = 0;

  kind = e_window_list_kind(f);
  if(cn->mxedt > 1 && (wpe_listsel_is_result_kind(kind) || kind == WPE_LISTKIND_PROJECT_FILES))
    e_ed_rahmen(cn->f[cn->mxedt - 1], 0);
  e_firstl(f, 1);
  e_data_schirm(f);
  if(searched)
    e_work_say_end(f, stopped, E_SEARCH_STOPPED);
  return(0);
}

int e_data_schirm(FENSTER * f)
{
  int             i, j;
  FLWND          *fw = e_window_list(f);
  WpeListKind     kind = e_window_list_kind(f);

  for(j = f->a.y + 1; j < f->e.y; j++)
    for(i = f->a.x + 1; i < f->e.x; i++)
      e_pr_char(i, j, ' ', f->fb->nt.fb);

  if(NUM_COLS_ON_SCREEN > 25)
  {
    if(wpe_listsel_is_result_kind(kind))
      e_list_draw_button(f, E_LIST_BUTTON_SHOW, "Show", 0);
    else if(wpe_listsel_is_sealed_kind(kind))
    {
      e_list_draw_button(f, E_LIST_BUTTON_ADD, "Add", 0);
      e_list_draw_button(f, E_LIST_BUTTON_EDIT, "Edit", 0);
      e_list_draw_button(f, E_LIST_BUTTON_DELETE, "Delete", 0);
      if(kind == WPE_LISTKIND_PROJECT_FILES)
        e_list_draw_button(f, E_LIST_BUTTON_OPTIONS, "Options", 0);
    }
    /* Project window auto-saves the .prj on close, so the exit button is
       labelled Save (Esc does the same -- consistent, no surprise). */
    e_list_draw_button(f, E_LIST_BUTTON_SAVE, "Save", -1);
  }

  if(NUM_COLS_ON_SCREEN > 25)
  {
    fw->xa = f->a.x + 3;
    fw->xe = f->e.x - 13;
  }
  else
  {
    fw->xa = f->a.x + 3;
    fw->xe = f->e.x - 2;
  }
  fw->mxa = f->a.x;
  fw->mxe = f->e.x;
  fw->mya = f->a.y;
  fw->mye = f->e.y;
  fw->xa = f->a.x + 3;
  fw->ya = e_list_first_row(f);
  fw->ye = f->e.y - 1;
#ifdef PROG
  if(kind == WPE_LISTKIND_PROJECT_FILES)
    fw->df = e_p_df[0];
#endif
  e_list_label(f, fw->xa, kind);
  e_mouse_bar(fw->xe, fw->ya, fw->ye - fw->ya, 0, fw->f->fb->em.fb);
  e_mouse_bar(fw->xa, fw->ye, fw->xe - fw->xa, 1, fw->f->fb->em.fb);
  e_pr_file_window(fw, 0, 1, f->fb->ft.fb, f->fb->fz.fb, f->fb->frft.fb);
  return(0);
}

/** What the list says when a key asks for the entry it does not have. */
#define E_DATA_NO_ENTRY_MSG "No entry in this list"

/**
 * e_data_list_action - Tell what a key asks of a list window.
 * @kind: the list window's kind (Function-Index, Grep, Find, Project,
 *        Variables, Install or Windows).
 * @c: the key.
 *
 * Enter (or Alt-S) opens the entry of a Function-Index, Grep, Find or Window
 * list. In the Project list Enter (or Alt-E) opens the file, Alt-A adds one,
 * Alt-D deletes one and Alt-O opens the project options. In Variables and
 * Install Alt-A adds, Alt-D deletes and Enter (or Alt-E) edits. This is the
 * one place a key becomes a list action; the rest of the dispatch and the
 * check for an entry work on the action.
 *
 * Return: the action, WPE_LIST_NONE for any other key.
 */
static enum wpe_list_action
e_data_list_action(WpeListKind kind, int c)
{
  if(wpe_listsel_is_result_kind(kind))
  {
    if(c == WPE_CR || c == AltS)
      return(WPE_LIST_OPEN);
    return(WPE_LIST_NONE);
  }
#ifdef PROG
  if(wpe_listsel_is_sealed_kind(kind))
  {
    if(c == AltA || c == EINFG)
      return(WPE_LIST_ADD);
    if(c == AltD || c == ENTF)
      return(WPE_LIST_DELETE);
    if(c == AltE || c == WPE_CR)
    {
      if(kind == WPE_LISTKIND_PROJECT_FILES)
        return(WPE_LIST_OPEN);
      return(WPE_LIST_EDIT);
    }
    if(kind == WPE_LISTKIND_PROJECT_FILES && c == AltO)
      return(WPE_LIST_OPTIONS);
  }
#endif
  return(WPE_LIST_NONE);
}

#ifdef PROG
/**
 * e_project_add_files - Add files to the open project through the add-files
 * manager.
 * @f: the project's file list, the window the caller's loop holds;
 * @fw: its rows; @kind: WPE_LISTKIND_PROJECT_FILES.
 *
 * What the user gets: the manager opens over the list and closes with the
 * files chosen.  A window key pressed in the manager (Alt-1 and so on) closes
 * it with nothing added and brings the window it names to the front: the
 * list is then no longer on top, so the caller leaves its loop and the next
 * key goes to that window, not to the list under it.  The list is marked
 * unsaved only when files were added.  When the manager's menus closed the
 * project, the list is gone and nothing of it is read.
 * Return: 1 when the list is still on top and its loop goes on, else 0.
 */
static int e_project_add_files(FENSTER *f, FLWND *fw, WpeListKind kind)
{
  ECNT *cn = f->ed;
  int slot = e_project_list_slot(kind);
  int before = fw->df ? fw->df->anz : 0;

  /* WpeHandleFileManager runs its own internal loop until WPE_ESC,
     so call it ONCE (as e_p_add_item does). Wrapping it in
     while(... != WPE_ESC) spins at 100% CPU when it returns 0 after
     losing focus (the FM window is no longer active). */
  WpeCreateFileManager(5, cn, NULL);
  WpeHandleFileManager(cn);
  /* The manager's menus can end the list (Project > Close Project): neither
     the window nor its rows are read again then. */
  if(!e_window_is_open(cn, f))
    return(0);
  e_p_df[slot] = fw->df;
  if(fw->df && fw->df->anz != before)
    f->save = 1;
  return(e_window_top(cn) == f);
}
#endif

int e_data_eingabe(ECNT * cn)
{
  FENSTER        *f = cn->f[cn->mxedt];
  FLWND          *fw = e_window_list(f);
  WpeListKind     kind = e_window_list_kind(f);   /* read once: f can be freed below */
  int             c = AltF;
  int             sealed;
  enum wpe_list_action action;

  fk_cursor(0);
  if(kind == WPE_LISTKIND_WINDOWS)
  {
    freedf(fw->df);
    fw->df = e_make_win_list(f);
  }
  while(c != WPE_ESC)
  {
    if(f->dtmd != DTMD_DATA)
      return(0);
#ifdef PROG
    if(kind == WPE_LISTKIND_PROJECT_FILES)
      fw->df = e_p_df[0];
#endif
    if(c == AltF)
      c = e_file_window(0, fw, f->fb->ft.fb, f->fb->fz.fb);
    /* The list is no longer the window in front (desk work ended it or
       raised another): nothing of it is read, the dispatcher enters the
       window on top. */
    if(c == WPE_TOP_CHANGED)
      return(0);
#if  MOUSE
    if(c == MBKEY)
      c = e_data_ein_mouse(f);
#endif
    action = e_data_list_action(kind, c);
    sealed = wpe_listsel_is_sealed_kind(kind);
    if(wpe_listsel_action_needs_entry(kind, action) &&
       !wpe_listsel_has(fw->df, fw->nf, sealed))
    {
      e_error(E_DATA_NO_ENTRY_MSG, 0, f->fb);
      c = AltF;
      continue;
    }
    if((action == WPE_LIST_OPEN && !sealed) || action == WPE_LIST_ADD)
    {
      if(kind == WPE_LISTKIND_FUNCTIONS)
        e_ed_man(wpe_listsel_name(fw->df, fw->nf, sealed), f);
      else if(kind == WPE_LISTKIND_GREP && e_edit(f->ed, wpe_listsel_name(fw->df, fw->nf, sealed)) == 0)
        e_rep_search(f->ed->f[f->ed->mxedt]);   /* only in the window just opened */
      else if(kind == WPE_LISTKIND_FOUND)
        e_edit(f->ed, wpe_listsel_name(fw->df, fw->nf, sealed));
      else if(kind == WPE_LISTKIND_WINDOWS)
        e_switch_window(f->ed->edt[fw->df->anz - fw->nf], f);
#ifdef PROG
      else if(kind == WPE_LISTKIND_PROJECT_FILES)
      {
        if(!e_project_add_files(f, fw, kind))
          return(0);
        c = AltF;
      }
      else if(kind == WPE_LISTKIND_PROJECT_VARIABLES || kind == WPE_LISTKIND_PROJECT_INSTALL)
      {
        e_p_add_df(fw, kind);
        e_p_df[e_project_list_slot(kind)] = fw->df;
        c = AltF;
      }
#endif
      if(wpe_listsel_is_result_kind(kind))
        return(0);
    }
#ifdef PROG
    else if(action == WPE_LIST_DELETE)
    {
      e_p_del_df(fw, kind);
      /* persist on each Delete, same as the menu path (#137).  A refusal
         was said by the writer and the window stays marked unsaved below,
         so closing it writes again. */
      e_prj_persist(f);
      c = AltF;
      f->save = 1;
    }
    else if(action == WPE_LIST_EDIT)
    {
      e_p_edit_df(fw, kind);
      c = AltF;
      f->save = 1;
    }
    else if(action == WPE_LIST_OPEN)
    {
      e_edit(f->ed, wpe_listsel_name(fw->df, fw->nf, sealed));
      c = WPE_ESC;
    }
    else if(action == WPE_LIST_OPTIONS)
    {
      e_project_options(f);
      c = AltF;
    }
#endif
    else if(c != AltF)
    {
      if(c == AltBl)
        c = WPE_ESC;
      else if(c == WPE_ESC)
        c = e_list_close_key(f);
      if(kind == WPE_LISTKIND_WINDOWS && e_is_list_close_key(f, c))
      {
        (void)e_window_close(f);   /* the Window list is ended: f is not used again */
        return(0);
      }
      if(kind == WPE_LISTKIND_PROJECT_FILES && e_is_list_close_key(f, c))
      {
        /* Persist added/removed files to the .prj on close, otherwise the
           in-memory list is lost when the project window is reopened.  A
           file that refuses keeps the window open, with the box shown.  It
           is the project list this loop holds that closes, never whatever
           is on top. */
        if(e_prj_save_before_close(f) != 0)
          return(0);
        fw->df = NULL;
        (void)e_window_close(f);
        return(0);
      }
      if(kind == WPE_LISTKIND_PROJECT_FILES && (!e_tst_dfkt(f, c) || !e_prog_switch(f, c)))
        return(0);
      if(kind > WPE_LISTKIND_PROJECT_FILES && e_is_list_close_key(f, c))
        return(c);
      else if(wpe_listsel_is_result_kind(kind) && !e_tst_dfkt(f, c))
        return(0);
      else
        c = AltF;
    }
  }
  return(e_list_close_key(f));
}

int e_get_funct_in(char *nstr, FENSTER * f)
{
  return(e_data_first(WPE_LISTKIND_FUNCTIONS, f->ed, nstr));
}

int e_funct_in(FENSTER * f)
{
  int             n, xa = 37, ya = 2, num = 8;
  OPTK           *opt = MALLOC(num * sizeof(OPTK));
  char            nstr[2];

  opt[0].t = "User Commands";
  opt[0].x = 0;
  opt[0].o = 'U';
  opt[1].t = "System Calls";
  opt[1].x = 0;
  opt[1].o = 'S';
  opt[2].t = "C-Lib.-Functions";
  opt[2].x = 0;
  opt[2].o = 'C';
  opt[3].t = "Devices & Netw. I.";
  opt[3].x = 0;
  opt[3].o = 'D';
  opt[4].t = "File Formats";
  opt[4].x = 0;
  opt[4].o = 'F';
  opt[5].t = "Games & Demos";
  opt[5].x = 0;
  opt[5].o = 'G';
  opt[6].t = "Environment, ...";
  opt[6].x = 0;
  opt[6].o = 'E';
  opt[7].t = "Maintenance Com.";
  opt[7].x = 0;
  opt[7].o = 'M';

  n = e_opt_sec_box(xa, ya, num, opt, f, 1);

  FREE(opt);
  if(n < 0)
    return(WPE_ESC);

  nstr[0] = '1' + n;
  nstr[1] = '\0';
  return(e_get_funct_in(nstr, f));
}

#endif
