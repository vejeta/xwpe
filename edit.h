#ifndef __EDIT_H
#define __EDIT_H
/* edit.h						  */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */
/*
                     Header file for FK-editor
*/

#ifndef VERSION
#define VERSION "1.6.3"
#endif

#include "Xwpe.h"
#include "WeString.h"
#include "options.h"

#include "model.h"
#include "keys.h"
#include "we_bindings.h"
#include "we_menus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include "we_paint.h"
#include "we_hold.h"        /* the one owner of waiting while a mouse button is held */
#include "we_path.h"       /* how long a path or a name the editor holds may be */
#include "we_fmt.h"         /* the one owner of a formatted text written into storage */
#include "we_read.h"        /* the one owner of reading a file by a name the editor did not choose */
#include "we_places.h"      /* where the user's home, state and configuration folders are */
#include "we_number.h"      /* what a number the user or a file gives the editor may be */
#include "we_fieldtake.h"   /* the copy of a dialog field's text out into a buffer */

/* What the File Manager shows of one listed entry, looked at in the folder the
   list was read from (known is 0 when nothing could be read of it). */
typedef struct {
 WpeSeen seen;
 int     known;
} WpeFileLook;
/* One look per name of a list, in the list's order. */
typedef struct {
 int          n;
 WpeFileLook *row;
} WpeFileLooks;
void wpe_file_looks_free(WpeFileLooks *looks);

#ifdef HAVE_LIBGPM
#include <gpm.h>
#endif

#ifdef UNIX
#include <unistd.h>
#include "unixmakr.h"
#include "unixkeys.h"

#ifndef TERMCAP
#include <curses.h>
#endif

extern int MENOPT;
#define MAXEDT 35

#endif

#define MAXLINES 10
#define MAXCOLUM 120
/* Markers a window keeps: Ctrl-K 0..9 sets one, Ctrl-O 0..9 goes back to it. */
#define E_MARKERS 10

#define WPE_NOBACKUP 1
#define WPE_BACKUP   0

#if  MOUSE
/* What the pointer readers publish about a press, the same on the terminal,
   the Linux console (GPM), X11 and Wayland.
     x, y  the cell of the press;
     k     the modifiers held at the press: E_MOUSE_MOD_* bits OR-ed together
           (0 when none), a meaning of its own, never a button;
     b     the buttons that were down at the press: E_MOUSE_BTN_* bits (0 when
           none).  The held-button owner reads this to know that a button was
           down, also when the release was read before it looked.
     when  when it was made, for the double click (we_click.h). */
struct mouse {
 int x;
 int y;
 int k;
 int b;
 EClickWhen when;
};

#define E_MOUSE_MOD_SHIFT 3
#define E_MOUSE_MOD_CTRL  4
#define E_MOUSE_MOD_ALT   8
#define E_MOUSE_BTN_LEFT   1
#define E_MOUSE_BTN_MIDDLE 2
#define E_MOUSE_BTN_RIGHT  4
#endif

#define DTMD_NORMAL        'n' /* Normal text file */
#define DTMD_MSDOS         'm' /* MS-DOS text file */
#define DTMD_HELP          'h' /* Help window */
#define DTMD_DATA          'D' /* Data/project windows */
#define DTMD_FILEMANAGER   'F' /* File manager */
/* File/directory dropdown of previous files/directories on the file manager */
#define DTMD_FILEDROPDOWN  'M'

#define DTMD_ISTEXT(x)     (x > 'Z')
#define DTMD_ISMARKABLE(x) (x > DTMD_HELP) /* Means end marks can be shown*/

/* FENSTER.ins value that marks a window whose text the user cannot change:
   the Help viewer, the clipboard/Show Buffer viewer, a locked file on disk and
   every tool/output pane (Messages, Watches, the AI pane).  Asked through
   wpe_window_closed_why, never compared by hand in new code. */
#define WPE_INS_READONLY   8

#include "we_listsel.h"     /* struct dirfile and the owner of a list's selected entry */
#include "we_closed.h"      /* the owner of "this window refuses this edit" */

typedef struct PNT {
 int x;
 int y;
} POINT;

typedef struct CLR {
 int f;
 int b;
 int fb;
} COLOR;

typedef struct PICSTR {
 void *buf;      /* saved SCREENCELL buffer (calloc'd) */
 POINT a;        /* anchor point (top-left) */
 POINT e;        /* end point (bottom-right) */
 unsigned generation;   /* the screen's size when saved (we_layout.h): a view of an older size is never put back */
} PIC;

/* What the Find, Replace and Grep dialogs' text fields take; the buffers of
   FIND hold one byte more, for the terminator. */
#define E_FIND_TEXT_MAX 128

typedef struct FND {
 char search[E_FIND_TEXT_MAX + 1], replace[E_FIND_TEXT_MAX + 1];
 char file[WPE_PATH_SIZE];   /* filename or pattern to search/open; its field takes WPE_PATH_FIELD_MAX */
 char *dirct;
 int sn;
 int rn;
 int past_start;  /* the last hit was looked for behind another one, where ^ is no more */
 unsigned int sw;
} FIND;

typedef struct frb {
 COLOR er;   /* editor window border and text */
 COLOR es;   /* special signs (maximize/kill) on editor window border */
 COLOR et;   /* normal text in editor window */
 COLOR ez;   /* marked text in editor window */
 COLOR ek;   /* found/marked word in editor window */
 COLOR em;   /* scrollbar */
 COLOR hh;   /* Help header */
 COLOR hb;   /* button in Help */
 COLOR hm;   /* marked word in Help */
 COLOR db;   /* breakpoint set */
 COLOR dy;   /* stop at breakpoint */
 COLOR mr;   /* submenu border */
 COLOR ms;   /* menu shortkey text */
 COLOR mt;   /* menu text */
 COLOR mz;   /* active menu text */
 COLOR df;   /* desktop */
 COLOR nr;   /* message window border and text */
 COLOR ne;   /* special signs (maximize/kill) on message window border */
 COLOR nt;   /* normal text for widgets in message window */
 COLOR nsnt; /* widget selector shortkey in message window */
 COLOR fr;   /* passive entry */
 COLOR fa;   /* active entry */
 COLOR ft;   /* normal data text */
 COLOR fz;   /* active, marked data text */
 COLOR frft; /* passive, marked data text */
 COLOR fs;   /* passive switch */
 COLOR nsft; /* switch selector shortkey */
 COLOR fsm;  /* active switch */
 COLOR nz;   /* normal/passive button text */
 COLOR ns;   /* button shortkey text */
 COLOR nm;   /* active button text */
 COLOR of;
 COLOR ct;   /* normal program text */
 COLOR cr;   /* reserved keywords in program */
 COLOR ck;   /* constants in program */
 COLOR cp;   /* preprocessor command */
 COLOR cc;   /* comments in program */
 /* The AI pane tells who wrote a line by its colour; the assistant's own
    text uses the editor text entry `et`.  These four sit after the program
    entries because Options > Colors addresses the struct as an array. */
 COLOR aiu;  /* AI pane: the user's lines ("You: ...") */
 COLOR aim;  /* AI pane: machinery ("[agent] ...", "[AI edit] ...", status) */
 COLOR aia;  /* AI pane: attention (">> ...", a key is awaited) */
 COLOR aie;  /* AI pane: errors */
 /* A breakpoint the debugger has not confirmed: drawn as the outline of the
    breakpoint bar.  After the AI entries for the same reason: the colour
    dialog's indexes into this struct must not move. */
 COLOR du;   /* breakpoint not confirmed */
 char dc;    /* desktop fill character */
 char ws;
} FARBE;

/* Options > Colors walks FARBE as an array from `er`: the AI pane's section
   is the fifth, its first entry `aiu` sits at this index, its names follow
   the program section's in the name table (which has no entry for `of`). */
#define COLOR_MODE_AI          4
#define COLOR_AI_FIRST_ENTRY   37
#define COLOR_AI_FIRST_NAME    36
#define COLOR_AI_ENTRIES       4

/* The Editor Colors example shows the unconfirmed breakpoint under the
   confirmed one and the stop line. */
#define OPT_UNCONFIRMED_BRK_LINE       16

/* The AI pane example in Options > Colors: the colour example box is drawn
   from screen row OPT_EXAMPLE_TOP_ROW, one line per role at these offsets;
   the mouse map (e_opt_bs_mouse_ai) reads the same rows. */
#define OPT_EXAMPLE_TOP_ROW            2
#define OPT_AI_EXAMPLE_USER_LINE       3
#define OPT_AI_EXAMPLE_REPLY_LINE      5
#define OPT_AI_EXAMPLE_MACHINERY_LINE  7
#define OPT_AI_EXAMPLE_ATTENTION_LINE  9
#define OPT_AI_EXAMPLE_ERROR_LINE      11
#define OPT_AI_EXAMPLE_USER_ROW      (OPT_EXAMPLE_TOP_ROW + OPT_AI_EXAMPLE_USER_LINE)
#define OPT_AI_EXAMPLE_MACHINERY_ROW (OPT_EXAMPLE_TOP_ROW + OPT_AI_EXAMPLE_MACHINERY_LINE)
#define OPT_AI_EXAMPLE_ATTENTION_ROW (OPT_EXAMPLE_TOP_ROW + OPT_AI_EXAMPLE_ATTENTION_LINE)
#define OPT_AI_EXAMPLE_ERROR_ROW     (OPT_EXAMPLE_TOP_ROW + OPT_AI_EXAMPLE_ERROR_LINE)

/* A block's two ends, its begin and its end. */
#define WPE_BLOCK_ENDS 2
/* The row of a debugger's stop mark (da.y) whose line was taken out: it is on
   no row, and whoever tells the user turns it into -1 (no mark). */
#define WPE_STOP_ROW_TAKEN (-2)

/* The places of a command's change, as the command named them. */
typedef struct {
 int top;                 /* the first row of the line the change begins in, -1 for no places */
 int rows_before, rows_after;   /* the rows from there to the end of the line it ends in, on each side */
 int from, gone;           /* the byte from there where text goes, and how many bytes go */
 int at, in;               /* the byte where text comes in, and how many bytes come */
 int travel;               /* E_BUFFER_MARKERS_*: what goes comes in there */
 int swap_first, swap_second;   /* two runs of rows from the top traded places: their lengths, or 0 */
 int copied;              /* that many rows from the top were copied right below themselves, or 0 */
} WpeMarkerPlaces;

/* Where each marker stood before a step and where the step left it, when the
   command named the places of its change (e_buffer_markers_carry_end). */
typedef struct {
 POINT before[E_MARKERS];
 POINT after[E_MARKERS];
 WpeMarkerPlaces places;   /* for a marker the user has set since */
} WpeMarkerView;

typedef struct undo {
 int type;
 POINT b, a, e;
 POINT redo_at;        /* E_UNDO_REDO_VIEW, E_UNDO_CURSOR_VIEW: where a Redo of the step leaves the cursor */
 POINT undo_at;        /* E_UNDO_CURSOR_VIEW: where an Undo of the step leaves the cursor */
 POINT key_at;         /* E_UNDO_KEY_AT: where the cursor was as the user pressed the key that made the
                          step; an Undo leaves it there, whatever else the record says */
 union {
  char c;
  void *pt;
 } u;
 struct undo *next;
 int flags;            /* E_UNDO_MORE, E_UNDO_EMPTIED (we_buffer.h) */
 int span;             /* a line record: the first line of the span */
 struct STR *old;      /* a line record: the lines that stood there before */
 int n_old, n_new;     /* a line record: how many stood there, how many stand now */
 int *brk;             /* breakpoint rows of removed lines, relative to the span
                          (a line record) or to b.y (a char record's pocket) */
 int nbrk;
 int nmk;              /* the markers whose text the step took out, */
 unsigned char mk_n[E_MARKERS];   /* their numbers */
 int mk_off[E_MARKERS];           /* the byte each stood on, from the span's first byte,
                          so an Undo or Redo puts each back on its character */
 int mk_to[E_MARKERS];            /* and the byte the step left each on, which a replay
                          finds it on only while the user has not set it again */
 WpeMarkerView *mk_view;          /* the newest record of a step: the places of all the
                          markers on both sides of it, or NULL; they go before mk_off */
 POINT blk_before[WPE_BLOCK_ENDS]; /* the newest record of a step of several
                          pieces: the block before the user's action and after
                          it, begin and end (E_UNDO_STEP_BLOCK) */
 POINT blk_after[WPE_BLOCK_ENDS];
 int change;           /* a line record made by a change bracket: 0 for a plain line
                          record, else what the user did ('a' typed, 'r' deleted,
                          's' replaced, 'p' overwrote), for the cursor and the block
                          after a replay */
 int at;               /* change != 0: the byte the change starts at, counted from the
                          first byte of the span, a line break one byte; negative when
                          the change starts in a row the record cut off its head.
                          Only the marks the replay carries read it. */
 int n_out, n_in;      /* change != 0: bytes the change took out at `at`, bytes it put in */
 POINT start_back, end_back;  /* change != 0: where the change starts and where its n_out
                          bytes end, as row and column of the rows a replay of this
                          record gives back */
 POINT start_fwd, end_fwd;    /* change != 0: the same two places in the rows the change
                          left, which the inverse record gives back */
 unsigned long long rows_now;   /* E_UNDO_SUMMED: a sum of the n_new rows the record left,
                          so a replay finds out whether they are still there */
 POINT blk_left[WPE_BLOCK_ENDS]; /* E_UNDO_BLOCK_KEPT: the block as the change left it;
                          a and e hold the block as the change found it */
 POINT caret_left;        /* E_UNDO_CARET_LEFT: the caret as the change left it; b is where it was */
 int eol_back;           /* E_UNDO_EOL: the line break style a replay of the record gives back */
 int bom_back, final_break_back;  /* E_UNDO_FILE_FORM: the byte order mark and the last line
                          break of the file, as a replay of the record gives them back */
}  Undo;

typedef struct STR {
 unsigned char *s;
 int len; /* Length of string not counting '\n' at the end */
 int nrc;
 int room; /* bytes of memory at s, the last of them always zero */
 int reflows; /* a line the editor said in a view: it wraps again when the window gets another width */
} STRING;

typedef struct BFF {
 STRING *bf; /* bf[i] is the i-th line of the buffer */
 POINT b;    /* cursor coordinates in window (at least in some contexts) */
 POINT mx; /* maximum column and line */
 int mxlines; /* number of lines */
 int cl, clsv;
 Undo *ud, *rd;
 struct CNT *cn;
 struct FNST *f;
 FARBE *fb;
 int history;          /* E_BUFFER_HISTORY_FULL or E_BUFFER_NO_HISTORY (a view) */
 int covered;          /* cover depth: splices inside record nothing */
 int step_depth;       /* step depth: records inside are one Ctrl-U */
 int step_pushed;      /* records pushed in the open step */
 int paste_join;       /* a paste streams into this buffer: each key's record joins the
                          paste's one (e_buffer_paste_join) */
 int step_refused;     /* the open step's first change was refused for want of memory:
                          every other change of the step is refused too */
 int undo_steps;       /* actions on ud: the bound cuts when one more comes */
 unsigned text_serial; /* counts every change of the text, recorded or not, and every
                          record linked or taken off: what a step token compares */
 unsigned run_serial;  /* one more than text_serial as the assistant's text last took the window; 0: never */
 int key_held;         /* a key of the user is being handled: key_at is the cursor as it began */
 POINT key_at;
 int typed_inside;     /* the letter the last key put in stands inside a place, and ends at this column of the
                          cursor's row; 0: it does not */
 int key_inside;       /* the same, of the key before the one being handled */
 unsigned typed_serial; /* text_serial as that letter went in */
 POINT typed_at;       /* the cursor as that letter left it */
 int key_first, key_last;        /* the rows the key's changes left, for e_buffer_key_settle; -1: none */
 POINT key_blk[WPE_BLOCK_ENDS];  /* the block and the markers as the key began */
 int key_blk_kind;
 POINT key_mk[E_MARKERS];
 POINT step_blk[WPE_BLOCK_ENDS]; /* the block when the open step began */
 int step_blk_kind;    /* what that block was: E_UNDO_BLOCK_SIGN, E_UNDO_BLOCK_LAST_LINE or 0 */
 POINT step_mk[E_MARKERS];  /* the markers when the open step began */
 int step_mk_named;         /* its command named the places of its change, so the step keeps
                               the markers' places on both sides */
 WpeMarkerPlaces step_places;   /* those places */
 int step_same_text;        /* the open step takes along what stands on the text (markers)
                               though the text reads the same after it: its record stays */
 int replaying;        /* the list a replay's inverses go to (E_BUFFER_REPLAY_*) */
 Undo *pocket;         /* the outermost cover's record: rows a covered deletion removes */
 const void *change_newest; /* what buffer_lone_change_begin gave the open change bracket */
 Undo *change_rec;     /* the record the open change bracket keeps; NULL when it keeps none */
 int change_depth;     /* change bracket depth: only the outermost one keeps a record */
 int change_lost;      /* the outermost bracket could not take its record and the change
                          went on: its end empties both lists */
 int change_cursor_after;   /* the cursor where the change ends is where Ctrl-R puts it */
 int change_lines;     /* mxlines when the outermost bracket began */
 int change_save;      /* the modified count, and every mark, as they stood then: a */
 POINT change_marks[5 + E_MARKERS];   /* change refused half way puts them back */
 int change_has_top, change_has_bot;   /* a row above / below the span stood then */
 unsigned long long change_top, change_bot;   /* the sums of those two rows */
 int replay_moved;     /* a replay was refused because its rows were no longer there */
 int replay_marked;    /* the replay marked the text it brought back, which the user had not marked */
 int syn_lo, syn_hi;   /* rows whose syntax state waits for depth 0; -1 when none */
 int shell;            /* 1: a private copy the owner made (e_buffer_shell_new) */
 int refusals;         /* a shell: how many changes in it were refused for memory */
 int view;             /* 1: a view the editor writes (e_buffer_mark_view): its rows
                          may be wider than mx.x, and no row-width check applies */
 int eol;              /* the file's line-ending style (E_EOL_LF, E_EOL_CRLF); zero is LF */
 int final_break;      /* E_FINAL_BREAK_HAD: the file ended on a line break; zero: it did not */
 int nul_dropped;      /* how many NUL bytes of the file were left out when it was read
                          (a row cannot hold one); the first Save asks, and clears it */
 int bom;              /* E_BOM_HAD: the file started with a UTF-8 byte order mark,
                          kept out of the rows and written back by a save */
} BUFFER;

typedef struct SCHRM {
 POINT mark_begin;
 POINT mark_end;
 POINT ks;
 POINT ai;             /* the end of the indent auto-indent just put on a line (unset: none) */
 int block_open;       /* 1: Ctrl-K B started the block and Ctrl-K K has not ended it, so
                          a plain move does not collapse it (Selection mode) */
 int block_sign;      /* 1: the user marked no block, an Undo or Redo marked the text it brought
                          back: it ends when the cursor leaves that text */
 int block_last_line;  /* 1: Ctrl-K L marked the last line of the text, so the block means its line break
                          too, though there is no row below it to end at */
 POINT pt[E_MARKERS];
 POINT fa;
 POINT fe;
 POINT a;
 POINT e;
 POINT c;
 FARBE *fb;
#ifdef DEBUGGER
 POINT da, de;
 int *brp;
 int *brp_room_for;   /* the owner's note of the room brp has: the array it is true of ... */
 int brp_room;        /* ... and how many ints it holds, so a row taken off can come back
                         without asking for memory (buffer_brp_reserve) */
#endif
} SCHIRM;

typedef struct OPTION {
 char *t;
 int x;
 int s;
 int as;
} OPT;

typedef struct WOPTION {
 char *t;
 int x, s, n, as;
} WOPT;

/* Lay out a status-bar button list left-to-right (see we_main.c). */
void e_pack_button_bar(WOPT *bar, int n, int x0, int gap);
/* The entries of an editor-window bar (see we_main.c). */
int e_editor_bar_size(WOPT *bar);
WOPT *e_plain_editor_bar(int style);
#include "we_bars.h"

typedef struct OPTKAST {
 char *t;
 int x;
 char o;
 int (*fkt)(struct FNST *);
} OPTK;

typedef struct {
 int position;
 int width;
 int no_of_items;
 OPTK *menuitems;
} MENU;

#include "we_write.h"           /* WpeFileIdentity: the file a window read */
typedef struct FNST {
 POINT a;         /* start corner of the box */
 POINT e;         /* other corner of the box */
 POINT sa;
 POINT se;
 char zoom;
 char placed_by_user; /* the user moved or sized it, or Cascade placed it: a
                         resize keeps its share of the screen, never puts it
                         back at its kind's own place */
 FARBE *fb;       /* color scheme */
 PIC *pic;        /* picture save below the box ??? */
 char *dirct;     /* working/actual directory */
 char *datnam;    /* window header text */
 int winnum;      /* ID number in parents structure ??? */
 unsigned long number; /* which window it is: unlike winnum, never given to another */
 char ins;
 char dtmd; /* (See DTMD_* defines) */
 int save;
 char *hlp_str;
 WOPT *blst;      /* status line text */
 int nblst;       /* no of options in the status line */
 int filemode, flg;
 WpeFileIdentity file_id; /* the file this window read: set by e_edit, e_recover and
                             a successful save, forgotten after each allocation */
 unsigned long file_gen;  /* how many writes of the editor's own that file had when this
                             window last read or wrote it (the write owner's count) */
 unsigned long file_hash; /* a digest of that file's bytes then, taken only when its time
                             is one second wide (0: the stamps are enough) */
 int write_refused;       /* the last save of this window was left unwritten because the
                             file changed since it knew it, and nobody was asked */
 WpeWindowCopies copies; /* the .ASV this window wrote and the .ESV it was recovered
                            from, this session: the only copies its close removes;
                            forgotten after each allocation */
 int window_file_state;  /* whether a file is behind the window (a file, a label the
                            editor writes itself, text from a pipe): written only
                            by the write owner, through wpe_write_window_*, and
                            forgotten after each allocation */
 int window_pipe_mark;   /* the word its frame shows for a window from a pipe:
                            read and written only by the write owner */
 int *c_sw;
 struct wpeSyntaxRule *c_st;
 struct CNT *ed;  /* parent control structure ??? */
 /* What this window holds, as the kind's owner records it (we_winkind.h).
    The block is opaque here on purpose: the three payloads are separate
    typed members of a struct only we_winkind.c may name, so no other file
    can read a list's rows as a file's text. */
 struct wpe_window_held *held_;
 FIND fd;
} FENSTER;

typedef struct CNT {
 int major, minor, patch; /* Version of option file. */
 int maxcol, tabn;
 int maxchg, numundo;
 int flopt, edopt;
 int mxedt;           /* max number of exiting windows */
 int curedt;          /* currently active window */
 int edt[MAXEDT + 1]; /* 1 <= window IDs <= MAXEDT, arbitrary order */
 int autoindent;
 char *print_cmd;
 char *dirct;         /* current directory */
 char *optfile;
 struct dirfile *sdf, *rdf, *fdf, *ddf, *wdf, *hdf, *shdf;
 FIND fd;
 FARBE *fb;
 FENSTER *f[MAXEDT + 1];
 char dtmd, autosv;
 int eol_default;     /* line-ending style of a new file (E_EOL_*): xwperc's Data key */
} ECNT;

/* The owner of "which kind of window is this, and what does it hold".  It is
   included here, beside the two structures it asks about, because every file
   that touches a window's payload needs it and the header names no member of
   either: the payload's own block stays private to we_winkind.c. */
#include "we_winkind.h"


/* structure for the windows in the file manager ??? */
typedef struct fl_wnd {
 int xa, ya;         /* its own box corner ??? */
 int xe, ye;
 int ia, ja;
 int nf;             /* selected field in dirfile df struct */
 int nxfo, nyfo;
 int mxa, mya;       /* parent box corners ??? */
 int mxe, mye;
 int srcha;
 struct dirfile *df; /* directory tree or file list: the rows as drawn */
 struct dirfile *names; /* a file list's names as the files have them (the rows' names
                           may be cut to the column), or NULL: what a command, a
                           type-ahead and the status row read */
 FENSTER* f;         /* the window itself */
 int stopped;        /* a file list the user stopped: it holds the names read so far */
} FLWND;

/* What a field remembers of being edited, so a redraw or a resize that
   re-enters it changes nothing: whether its whole text is still "fresh" (the
   first letter would replace it), the caret and the scroll.  It belongs to the
   field's own record (a dialog's widget, the File Manager's name), is set
   when the user moves to the field or the box opens (forget), and is kept
   only by an edit that a resize interrupted: any other way out forgets it. */
typedef struct {
 int known;    /* 0: the user has not been in this field since he moved to it */
 int fresh;    /* the first letter replaces the text */
 int caret;    /* byte offset of the caret */
 int scroll;   /* byte offset of the first column shown */
} WpeFieldMemory;

typedef struct FLBFF {
 struct dirfile *cd; /* current directory */
 struct dirfile *dd; /* list of directories in the current dir. */
 struct dirfile *df; /* list of files in the current dir. */
 struct fl_wnd *fw;  /* window for file list */
 struct fl_wnd *dw;  /* window for dir tree */
 char *rdfile;       /* file pattern entered for searching */
 char sw;
 char prj_sel;       /* project-picker mode: FM_PRJ_* (0 when not a picker) */
 int xfa, xfd, xda, xdd;
 char one_list;      /* too narrow for two lists: only @side's is drawn */
 char tree_unplaced; /* the tree waits for its first drawing to be rolled to the folder shown */
 char side;          /* FM_SIDE_*: which of the two the keys were last in */
 WpeFieldMemory name_mem;   /* the name entry and the folder entry remember an edit */
 WpeFieldMemory dir_mem;    /* a resize interrupted */
} FLBFFR;

/* FLBFFR.side values: the files with their Name field, or the tree with its Directory field. */
#define FM_SIDE_FILES 0
#define FM_SIDE_TREE  1

/* FLBFFR.prj_sel values: how the File Manager treats the chosen name. */
#define FM_PRJ_NONE 0   /* ordinary File Manager (not a project picker) */
#define FM_PRJ_OPEN 1   /* Open Project: selection opens an existing .prj */
#define FM_PRJ_NEW  2   /* New Project: the typed name is created, then opened */

typedef struct {
 int x, y;
 char *txt;
 int owed;        /* the words changed and the screen still shows older ones */
 int old_cells;   /* ... and how many cells those take */
} W_O_TXTSTR;

/* The rows of words of a box that asks, of which the engine keeps whether each was drawn in view. */
#define E_OPT_SEEN_MAX 512

typedef struct {
 int xt, yt, xw, yw, nw, wmx, nc, sw;
 int nw_full;     /* the width its author gave the entry: nw is narrower while the frame is cut */
 int lines_key;   /* key returned when a paste brings line breaks, 0: drop them */
 char *header;
 char *txt;
 struct dirfile **df;
 WpeFieldMemory mem;   /* a resize in the middle of an edit leaves the edit as it was */
 unsigned edits;       /* visits in which the user changed the text, since the program last put it there */
} W_O_WRSTR;

typedef struct {
 int xt, yt, xw, yw, nw, nc, num, sw;
 const WpeNumberType *type;   /* its range and its places, set by e_number_field_init */
 char *header;
 WpeFieldMemory mem;
} W_O_NUMSTR;

typedef struct {
 int x, y, nc, sw, num;
 char *header;
} W_O_SSWSTR;

typedef struct {
 int x, y, nc, sw;
 char *header;
} W_O_SPSWSTR;

typedef struct {
 int num, np;
 W_O_SPSWSTR **ps;
} W_O_PSWSTR;

typedef struct {
 int x, y, nc, sw;
 char *header;
 int (*fkt)(FENSTER *f);
 int costs;       /* its answer cannot be taken back or gives something away: refused until all the words were in view */
} W_O_BTTSTR;

typedef struct W_OPTSTR {
 int xa, ya, xe, ye, bgsw, crsw;
 int frt, frs, ftt, fts, fst, fss, fsa, fbt;
 int fbs, fbz, fwt, fws;
 int tn, sn, pn, bn, wn, nn;
 const char *name;
 PIC *pic;
 W_O_TXTSTR **tstr;
 W_O_SSWSTR **sstr;
 W_O_PSWSTR **pstr;
 W_O_BTTSTR **bstr;
 W_O_WRSTR  **wstr;
 W_O_NUMSTR **nstr;
 FENSTER *f;
 struct WpeBox *box;   /* the layout owner's box while the dialog runs (we_layout.h) */
 int clipped_answers;  /* a question whose frame the screen cannot hold is answered by its
                          letters (the quit boxes); every other takes Esc alone */
 struct WpeAsk *ask;   /* the question this box asks, NULL for one the user
                          types or moves in (we_paint.h): a message box asks,
                          a dialog does not */
 int guard_row;        /* its row (from the box's top) for the line that says how
                          to answer a key that came too soon */
 int guarded;          /* a question the program opened for him: a plain key
                          answers it only after a second of silence */
 int letters_off;      /* ... and whose yes starts a command: no plain letter
                          answers it at all, and Enter only behind his Tab */
 int text_typed;       /* he typed text under it: the box's line names the file it goes to */
 int text_full;        /* the store of kept keys is nearly full: the box's line says what he types is lost */
 char text_file[96];   /* the name of the window that text goes to (the one he saw under the box),
                          copied when the box opens: the window itself may end while the box stands */
 int (*reflow)(struct W_OPTSTR *o, void *ud);   /* builds the static parts (words, buttons, frame) again for
                          the screen as it is now; NULL for a dialog of fixed size (we_opt.c: e_opt_box_refresh) */
 void *reflow_ud;      /* what the hook builds from: the text and the table it was first built from */
 int laid_cols, laid_rows;   /* the screen the contents were built for */
 int laid_cut;         /* ... and whether it was under the editor's least grid then */
 int reflowed;         /* the hook ran since the loop last looked: focus and quiet second are settled again */
 int vx, vy;          /* how far the contents are scrolled left and up inside a frame the
                          screen cut: every widget's x and y already hold it (0: whole) */
 int focus_sw;         /* the code of the widget that has the focus, 0 before the first */
 unsigned char words_viewed[E_OPT_SEEN_MAX]; /* 1 for each row of words (tstr) the box has drawn in view */
 int pin_y;            /* a question the screen cuts: the rows its buttons are moved up, so they stand in view */
 int words_only;       /* 1 once a question's words scroll alone (vy) above its pinned buttons */
 int prefix_waits;     /* a prefix (Ctrl-K, Alt-A) whose letter has not come yet: a new size came between them; 0 for none */
 int after_foreign;    /* a key this question does not know came, and no second without a key since */
 int not_at_once;      /* his own question after such a key: his next yes has its second too */
} W_OPTSTR;

typedef struct wpeOptionSection {
 char *section;
 int (*function)(ECNT *cn, char *section, char *option, char *value);
} WpeOptionSection;



/*   we_main.c   */
extern struct CNT *WpeEditor;

void e_ini_desk(ECNT *cn);
void e_show_empty_desk(ECNT *cn);
void FARBE_Init(FARBE *fb);
FARBE *e_ini_farbe();
int e_switch_blst(ECNT *cn);
void e_use_editor_bar(FENSTER *f, WOPT *bar);
int e_lsp_bar_wanted(FENSTER *f);
void e_refresh_editor_bars(ECNT *cn);
void e_pick_editor_bars(ECNT *cn);
void e_bottom_bar_repaint(ECNT *cn);
void e_row_bar_take(FENSTER *f);
void e_row_bar_after_box(ECNT *cn);
int e_give_debug_bar(FENSTER *f);
void e_give_opened_file_bar(FENSTER *f);
int e_give_pane_bar(FENSTER *f);
int e_debug_bar_wanted(ECNT *cn);
void e_free_find(FIND *fd);

/*   we_block.c   */
int e_blck_del(FENSTER *f);
int e_blck_dup(char *dup, FENSTER *f);
int e_block_marks_nothing(BUFFER *b, const SCHIRM *s);
int e_show_clipboard(FENSTER *f);
int e_edt_del(FENSTER *f);
int e_edt_copy(FENSTER *f);
/* What e_edt_copy_block, the silent copy step, returns. */
#define E_COPY_DONE 1
#define E_COPY_NOTHING_MARKED 0
#define E_COPY_NOT_DONE (-1)
int e_edt_copy_block(FENSTER *f);
int e_edt_einf(FENSTER *f);
void e_clip_pull_os_into_buffer(FENSTER *w0);
int e_blck_move(FENSTER *f);
/* what a block move, copy or delete returns */
#define E_BLOCK_MOVED        0    /* the block landed */
#define E_BLOCK_NOT_MOVED  (-1)   /* nothing to move, or refused where it was dropped */
#define E_BLOCK_NOMEM      (-2)   /* refused for want of memory: nothing changed */
int e_blck_copy(FENSTER *f);
/* the modes of Change Case (Ctrl-K D), in the order its dialog lists them */
#define E_CASE_DOWN   0   /* every character down */
#define E_CASE_UP     1   /* every character up */
#define E_CASE_WORDS  2   /* the first character of each word up */
#define E_CASE_LINE   3   /* the first character of each line up */
int e_blck_changecase(FENSTER *f, int mode);
int e_blck_begin(FENSTER *f);
int e_blck_end(FENSTER *f);
int e_blck_hide(FENSTER *f);
int e_find(FENSTER *f);
int e_replace(FENSTER *f);
int e_goto_line(FENSTER *f);
void e_goto_place(FENSTER *f, int line, int col);
int e_marker_set_command(FENSTER *f);
int e_changecase_dialog(FENSTER *f);
int e_blck_to_left(FENSTER *f);
int e_blck_shift_left(FENSTER *f);
int e_unindent(FENSTER *f);
int e_lines_len_at(BUFFER *b, int y);
/* The cursor on a line whose indent a command is about to change. */
typedef struct {
 int line;             /* the file's line */
 int byte;             /* the cursor's place in it */
 int len;              /* the bytes of the line */
 int indent;           /* the blanks it begins with */
} ECursorInLine;
void e_cursor_in_line_note(BUFFER *b, ECursorInLine *c);
void e_cursor_in_line_keep(BUFFER *b, const ECursorInLine *c);
int e_delete_to_eol_command(FENSTER *f);
int e_delete_word_left_command(FENSTER *f);
int e_delete_word_right_command(FENSTER *f);
int e_delete_line_command(FENSTER *f);
int e_cursor_window_top(FENSTER *f);
int e_cursor_window_bottom(FENSTER *f);
int e_help_page_end_command(FENSTER *f);
int e_help_marks_delete_command(FENSTER *f);
int e_help_mark_button(FENSTER *f);
int e_help_mark_highlight(FENSTER *f);
int e_help_mark_header(FENSTER *f);
int e_keys_use_modern(FENSTER *f);
int e_keys_use_borland(FENSTER *f);
int e_blocks_use_selection(FENSTER *f);
int e_blocks_use_anchor(FENSTER *f);
int e_blocks_use_wordstar(FENSTER *f);
int e_comment_toggle(FENSTER *f);
int e_comment_add(FENSTER *f);
int e_comment_remove(FENSTER *f);
int e_line_move_up(FENSTER *f);
int e_line_move_down(FENSTER *f);
int e_line_duplicate_up(FENSTER *f);
int e_line_duplicate_down(FENSTER *f);
int e_blck_to_right(FENSTER *f);
int e_blck_read(FENSTER *f);
int e_blck_write(FENSTER *f);
int e_rep_search(FENSTER *f);
int e_rep_search_previous(FENSTER *f);
int e_find_next(BUFFER *b, SCHIRM *s, FIND *fd);
void e_find_resume_check(BUFFER *b);

/*******************************************************************************/
/* (FENSTER *)f                                   */
/*            |                                   */
/*            +->(POINT)e.(int)x,y                */
/*            |         e.x=max_visible_cols_+1   */
/*            |         e.y=max_visible_lines_+1  */
/*            |                                   */
/*            +->(POINT)a.(int)x,y                */
/*            |         a.x=seems to always be 0  */
/*            |         a.y=seems to always be 1  */
/*            |                                   */
/*            +->(SCHIRM)s                        */
/*            |                                   */
/*            |  there's lots more in this struct */
/*            |                                   */
#define NUM_LINES_OFF_SCREEN_TOP	(e_window_screen(f)->c.y)
#define NUM_LINES_ON_SCREEN	(f->e.y - f->a.y)
#define LINE_NUM_ON_SCREEN_BOTTOM	(NUM_LINES_ON_SCREEN + NUM_LINES_OFF_SCREEN_TOP - 1)
      
/*this seems to include the scroll bar to the right*/
/*it's values is always +1 to the actual visible columns*/
#define NUM_COLS_ON_SCREEN_SAFE (((f->e.x - f->a.x) < (e_window_text(f)->mx.x+1)) ? (f->e.x - f->a.x) : (e_window_text(f)->mx.x+1))
#define NUM_COLS_ON_SCREEN	(f->e.x - f->a.x)
      
#define NUM_COLS_OFF_SCREEN_LEFT	(e_window_screen(f)->c.x)
#define COL_NUM_ON_SCREEN_RIGHT	(NUM_COLS_ON_SCREEN + NUM_COLS_OFF_SCREEN_LEFT - 1)

/*(LINE_NUM_ON_SCREEN_BOTTOM,COL_NUM_ON_SCREEN_RIGHT)*/
/*	is the coordinate for the lower right corner*/
/******************************************************************************/

/*   we_edit.c   */
int e_edit(ECNT *cn, char *filename);
BUFFER *e_edit_read_headless(BUFFER *like, FILE *fp);
int e_edit_outcome(ECNT *cn, char *filename, WpeReadOutcome *why);
int e_edit_new_unnamed(ECNT *cn);
int e_open_messages_file(ECNT *cn, char *name);
/* The one opener of windows: a file of the user's, or one of the editor's
   own, by the kind asked for (we_winkind.h).  A window found is raised by
   e_window_open and left where it is by the ones below.  A pane the user did
   not ask to go to is opened behind the window he types in. */
int e_window_open(ECNT *cn, const WpeWindowAsk *ask, WpeReadOutcome *why);
FENSTER *e_window_pane_open(ECNT *cn, WpePane pane);
FENSTER *e_window_pane_open_behind(ECNT *cn, WpePane pane);
/* Bytes of one row of the assistant's pane: a full pane row (80 columns) of
   four-byte characters, and room for its line end. */
#define E_ASSISTANT_ROW_BYTES 400
FENSTER *e_window_view_open(ECNT *cn, WpePane kind, const char *label, const char *source);
int e_eingabe(ECNT *e);
void e_text_keys_write(FENSTER *f, int (*writes)(int));
void e_text_command_done(FENSTER *f, int wrote);
void e_paint_desk_ready(void);
void e_layout_desk_ready(void);
int e_tst_cur(int c, ECNT *e);
int e_tst_fkt(int c, ECNT *e);
int e_ctrl_k(FENSTER *f);
int e_ctrl_o(FENSTER *f);
int e_tst_dfkt(FENSTER *f, int c);
int e_blk(int anz, int xa, int ya, int col);
int e_car_ret(BUFFER *b, SCHIRM *s);
void e_selection_collapse(FENSTER *f);
void e_select_word_at_cursor(BUFFER *b);
void e_selection_end(FENSTER *f);
void e_selection_redo_ends_here(FENSTER *f, int n);
int e_opt_block_wordstar(int edopt);
int e_selection_range(FENSTER *f, POINT *begin, POINT *end);
int e_car_ret_split(BUFFER *b, SCHIRM *s);
/* An editing action's own pieces, run on the owner's copy of the rows they
   change: @top is the row of the user's text that the copy's row 0 holds,
   @plan what the action read from the user's text before the copy. */
typedef void (*EEditPieces)(BUFFER *b, SCHIRM *s, int top, void *plan);
int e_edit_action_run(BUFFER *b, int y0, int y1, int point, const char *what,
  EEditPieces pieces, void *plan);
void e_status_keep_nomem(const char *what);
void e_cursor_pos_only(FENSTER *f);
int e_cursor_display_col(FENSTER *f);
void e_cursor(FENSTER *f, int sw);
void e_paint_after_close_box(void);
void e_window_thumbs_show(FENSTER *f);
void e_thumb_draw(int x, int y, int n, int sw, int frb, int iold, int inew);
/* What a character primitive returns when the buffer's owner refused the
   change (a window the user cannot change): nothing was changed. */
#define E_CHAR_REFUSED (-1)
/* What the user is told when a command meets such a window. */
#define E_SAY_READ_ONLY "Read-only window: the text is unchanged"
/* What the user is told when a window waits for an assistant reply. */
#define E_SAY_ASSISTANT_BUSY "The assistant is working on this window (Esc cancels)"
/* What the user is told when a command that works on text is asked of a
   window that holds none (the File Manager, a list window, a dropdown).
   The command's own name fills the line, so the answer says which command
   was refused and never changes a file the user is not looking at. */
#define E_SAY_NEEDS_TEXT "%s needs a text window"
/* The word a command without a name of its own is refused with. */
#define E_SAY_NEEDS_TEXT_DEFAULT "This command"
/* The longest action name the line is built for; a longer one is cut. */
#define E_SAY_NEEDS_TEXT_ACTION_MAX 40
#define E_SAY_NEEDS_TEXT_ROOM \
 (sizeof E_SAY_NEEDS_TEXT + E_SAY_NEEDS_TEXT_ACTION_MAX)
/* What the user is told when a command finds nothing to act on.  One line on
   the bottom row, the same from a key, a menu or the palette, never a box. */
#define E_SAY_NOTHING_MARKED "Nothing is marked: the text is unchanged"
#define E_SAY_CLIPBOARD_EMPTY "The clipboard is empty: nothing pasted"
#define E_SAY_CLIP_NOT_HANDED "Other programs did not get the copy: it is in the editor's clipboard only"
#define E_SAY_CLIP_OWN_PASTED "Other programs did not get the copy: the editor's own copy is pasted"
#define E_SAY_NO_UNDO "No more Undo"
#define E_SAY_NO_REDO "No more Redo"
#define E_SAY_UNDO_STOPPED "Undo stopped: the text is unchanged."
#define E_SAY_REDO_STOPPED "Redo stopped: the text is unchanged."
/* Room for a stopped line and the sentence that tells the keys it dropped. */
#define E_SAY_STOPPED_ROOM 512
#define E_SAY_NO_DEBUG_SESSION "No debug session"
/* The room for the line that tells how many NUL bytes a read left out, and
   for the question before the Save that would write the file without them. */
#define E_NUL_SAY_MAX 96
#define E_NUL_ASK_MAX 256
int e_del_nchar(BUFFER *b, SCHIRM *s, int x, int y, int n);
int e_ins_nchar(BUFFER *b, SCHIRM *sch, unsigned char *s, int xa, int ya,
  int n);
void e_line_make_hard_empty(BUFFER *b, int y);
int e_replace_occurrence(BUFFER *b, SCHIRM *s, int x, int y, int sn,
  unsigned char *text, int rn);
void e_ins_point_at(BUFFER *b, int y, int off, POINT *p);
int e_put_char(int c, BUFFER *b, SCHIRM *s);
int e_su_lblk(int xa, char *s);
int e_su_rblk(int xa, char *s);
void e_zlsplt(FENSTER *f);
void WpeFilenameToPathFile(char *filename, char **path, char **file);
int e_lst_zeichen(int x, int y, int n, int sw, int frb, int max, int iold,
  int new);
void e_mouse_bar(int x, int y, int n, int sw, int frb);
#include "we_utf8.h"            /* what a character is: static inline, one rule */
int e_add_undo(int sw, BUFFER *b, int x, int y, int n);
int e_make_undo(FENSTER *f);
int e_make_redo(FENSTER *f);
char *e_buffer_to_text(BUFFER *b);   /* we_buffer.c */
void e_window_show_replaced_text(FENSTER *f);   /* we_edit.c */
int e_make_rudo(FENSTER *f, int sw);
int e_autosave(FENSTER *f);
/* The name of a window's autosave or emergency-save file: its name and an
   ending, or NULL when that does not fit the buffer. */
char *e_make_postf(char *out, size_t n, const char *name, const char *pf);
/* The full path of a window's copy (@suffix ".ASV" or ".ESV") in its own
   folder, on the heap, or NULL when the name does not fit or the file system
   cannot hold such a name (a DOS one). */
char *e_copy_path(FENSTER *f, const char *suffix);

/*   we_e_aus.c   */
void e_cls(int frb, int chr);
int e_puts(char *s, int xa, int ya, int frb);
void e_pr_str(int x, int y, const char *str, int col, int b2, int n2, int col2,
  int col3);
void e_pr_str_inside(int left, int right, int y, const char *str, int col);
int e_pr_zstring(char *s, int x, int y, int n, int fb);
int e_schr_nchar(char *s, int x, int y, int n, int max, int frb);
void e_pr_nstr(int x, int y, int n, char *str, int col, int col2);
void e_pr_nstr_cut(int x, int y, int n, char *str, int col, int col2, int cut);
void wpe_field_memory_forget(WpeFieldMemory *m);
void wpe_field_memory_go_on(WpeFieldMemory *m, const char *text, int width);
int e_schreib_zif(char *text, int x, int y, int max, int ft, int fs, WpeFieldMemory *m);
int e_schreib_leiste(char *s, int x, int y, int n, int max, int ft, int fs);
int e_schreib_leiste_lines(char *s, int x, int y, int n, int max, int ft, int fs,
                           int lines_key, WpeFieldMemory *m);
void e_field_note_edit(void);
int e_field_take_edit(void);
int e_schr_nzif(int num, int x, int y, int max, int col);
int e_pr_str_wsd(int x, int y, char *str, int col, int b2, int n2, int col2,
  int bg, int nd);
int e_pr_str_scan(int x, int y, char *str, int col, int b2, int n2, int col2,
  int bg, int nd);

#ifdef UNIX
/*   we_fl_unix.c   */
int WpeCreateFileManager(int sw, ECNT *cn, char *dirct);
void e_fm_centered_geometry(FENSTER *f);
int e_fm_field_row(const FENSTER *f);
void e_list_window_geometry(FENSTER *f);
/* The buttons of a list window, counted from its lower edge up. */
typedef enum {
  E_LIST_BUTTON_SAVE = 1,
  E_LIST_BUTTON_SHOW = 2,        /* Show and Delete share a place: no window has both */
  E_LIST_BUTTON_DELETE = 2,
  E_LIST_BUTTON_EDIT = 3,
  E_LIST_BUTTON_ADD = 4,
  E_LIST_BUTTON_OPTIONS = 5
} E_ListButton;
int e_list_button_row(const FENSTER *f, E_ListButton button);
int WpeDrawFileManager(FENSTER *f);
int WpeManagerFirst(FENSTER *f);
int WpeManager(FENSTER *f);
int WpeSaveAsManager(FENSTER *f);int WpeSaveAsManagerTitled(FENSTER *f, char *title);
/* we_term.c: the end of a terminal paste (see e_t_paste_ended) */
extern void (*e_paste_end_hook)(void);
/* we_term.c: set by a reader that puts its repaint off while a paste streams.
   The terminal reader calls it when no more bytes are ready, and every
   E_T_PASTE_PACE_MS while they keep coming; it returns 1 when the key loop is
   to go round at once to paint what is owed. */
extern int (*e_paste_pace_hook)(void);
/* we_e_aus.c: control bytes of a paste that a field or the assistant's prompt
   left out, and the line that says how many when the paste ends. */
void e_paste_left_out(int n);
void e_paste_left_out_say(void);
/* 1 when key @c of a streaming paste is none a one-line input takes. */
int e_pasted_control_byte(int c);
/* we_edit.c: a control byte that is no Tab or line end; the window that takes none (the composer) */
int e_text_byte_is_control(int c);
int e_window_limited(const FENSTER *f);
extern int g_paste_end_wanted;
/* we_e_aus.c: the one wording of "this input is full" */
int e_input_limit_words(char *buf, size_t n, int limit);
void e_input_limit_say(int limit);
int WpeExecuteManager(FENSTER *f);

int WpeHandleFileManager(ECNT *cn);
char *e_fm_tree_subdir(const FLBFFR *b);
int WpeGrepFile(char *file, const FIND *fd);
int WpeRemove(char *file, FENSTER *f);

int WpeFindWindow(FENSTER *f);
int WpeGrepWindow(FENSTER *f);

struct dirfile *WpeSearchFiles(FENSTER *f,
                               char *dirct, char *file, const FIND *fd,
                               struct dirfile *df);
int WpeShell(FENSTER *f);
int WpePrintFile(FENSTER *f);
int e_rename(char *file, char *newname, FENSTER *f);
int WpeFileManagerOptions(FENSTER *f);
int WpeShowWastebasket(FENSTER *f);
int WpeDelWastebasket(FENSTER *f);
int WpeWastebasketEmptyAtExit(FENSTER *f);
void WpeWastebasketEndworkRegister(void);
int e_copy(char *file, char *newname, FENSTER *f);
int e_link(char *file, char *newname, FENSTER *f);
int e_duplicate(char *file, FENSTER *f);
int WpeMakeNewDir(FENSTER *f);
int WpeFileDirAttributes(char *filen, FENSTER *f);
int WpeDirDelOptions(FENSTER *f);
int e_ed_man(char *str, FENSTER *f);
#endif
char *WpeGetCurrentDir(ECNT *cn);
struct dirfile *WpeCreateWorkingDirTree(int sw, ECNT *cn);
char *WpeAssemblePath(char *pth, struct dirfile *cd, struct dirfile *dd, int n, 
                      FENSTER *f);
struct dirfile *WpeGraphicalFileList(struct dirfile *df, const WpeFileLooks *looks, int sw, ECNT *cn);
void e_fl_say_forget(FLWND *fw);
void WpeFileListFill(struct dirfile **names, FLWND *fw, char *pattern, int fmode, int sw, ECNT *cn);
struct dirfile *WpeFolderTreeRead(FENSTER *f, FLBFFR *b, char *path);
struct dirfile *WpeGraphicalDirTree(struct dirfile *cd, struct dirfile *dd,
                                    ECNT *cn);



/*   we_unix.c   */
const char *e_lib_dir(void);   /* data-file dir: $XWPE_LIB or LIBRARY_DIR */
char *e_lib_file(const char *name); /* <libdir>/<name>, or <name>_eng (build-tree fallback) */

/*   we_fl_fkt.c   */
char *e_mkfilename(char *dr, char *fn);
struct WpeEolInfo;
int e_read_file_into(FILE *fp, BUFFER *b, int x, int y, int manpage,
                     struct WpeEolInfo *info, POINT *end);
int e_new(FENSTER *f);
int e_m_save(FENSTER *f);
int e_save(FENSTER *f);
int e_saveall(FENSTER *f);
int e_quit(FENSTER *f);
char *e_new_qual(char *s, char *ns, char *sb);
char *e_bakfilename(char *s);
int freedf(struct dirfile *df);
int e_fl_sel_len(FLWND *fw);
int e_file_window(int sw, FLWND *fw, int ft, int fz);
int e_pr_file_window(FLWND *fw, int c, int sw, int ft, int fz, int fs);
int e_help_last(FENSTER *f);
int e_help_comp(FENSTER *f);
int e_help(FENSTER *f);
int e_help_loc(FENSTER *f, int sw);
int e_help_free(FENSTER *f);
int e_help_ret(FENSTER *f);
int e_topic_search(FENSTER *f);

/*   we_hfkt.c   */
int e_str_len(const unsigned char *s);
#if 0
int e_str_nrc(unsigned char *s);
int e_toupper(int c);
#else
#define e_str_nrc(s) strlen(s)
/* Keep toupper() limited to the unsigned-char range it is defined for.
   ncurses keycodes (KEY_DOWN=258, AltE=273, ...) are >0xff; macOS' BSD
   libc treats them as Unicode codepoints under a UTF-8 locale and maps
   them to "uppercase" neighbours (e.g. toupper(273)=272 = U+0111 -> U+0110),
   which silently rewrites AltE into AltW and Down into End in the menu loop.
   glibc happens not to do this, hiding the bug on Linux.  Implemented as
   a static inline (not a macro) so the argument is evaluated exactly once
   -- callers do e_toupper(e_getch()) and a macro would read input twice. */
static inline int e_toupper(int c)
{
  return (c >= 0 && c <= 0xff) ? toupper(c) : c;
}
#endif
/**
 * wpe_pixel_to_cell - The column or row a pixel of the window is in.
 * @pixel: the pixel's x or y, counted from the window's top left corner.
 * @cell_size: the font's cell width or height in pixels, more than zero.
 *
 * What the user gets: a click on the first pixel of a cell and on its last
 * are both taken in that cell, on X11 and on Wayland alike, because the
 * grid starts at the corner of the window and a cell is the font's.  It is
 * the quotient, never a rounding: the last pixel is not the next cell.
 * Return: the cell's number.
 */
static inline int wpe_pixel_to_cell(int pixel, int cell_size)
{
  return pixel / cell_size;
}
int e_num_kst(char *s, int num, const WpeNumberType *type, FENSTER *f, int n, int sw);
COLOR e_s_x_clr(int f, int b);
COLOR e_n_x_clr(int fb);
#ifdef UNIX
COLOR e_s_t_clr(int f, int b);
COLOR e_n_t_clr(int fb);
#endif
POINT e_set_pnt(int x, int y);
int e_pr_uul(FARBE *fb);
int e_status_bar_limit(void);
void e_bottom_row_text(FARBE *fb, const char *text);
void e_bottom_row_box_opens(void);
void e_bottom_row_box_gone(void);
void e_status_paint(FARBE *fb, const char *text);
void e_status_hold(const char *text);
int e_status_room(void);
int e_status_keep_until_free(const char *text);
void e_status_say_when_free(const char *text);
void e_status_stand(const char *text);
/* What the question "is the line still true?" answers. */
#define E_STATUS_OVER  0   /* no: it leaves the row */
#define E_STATUS_NEWS  1   /* yes, and his next key takes it away once he has had time to read it */
#define E_STATUS_STAYS 2   /* yes, and no key takes it away */
void e_status_stand_while(const char *text, int (*still)(void));
void e_status_stand_end(void);
void e_status_stand_words(const char *(*words)(void));
void e_status_stand_words_end(const char *(*words)(void));
void e_status_words_changed(void);
void e_status_words_take(void);
void e_status_stand_gives_way(void);
int e_status_holds(void);
void e_status_say_at_start(FENSTER *f, const char *text);
int e_status_held_is(const char *text);
const char *e_status_held_begins(const char *head);
void e_status_over(const char *text);
int e_status_keep_under(const char *text);
int e_status_drop_held(void);
int e_status_drop_held_line(const char *text);
void e_status_take_back(const char *text);
void e_status_key_pressed(FENSTER *f);
void e_status_cursor_moved(FENSTER *top);
int e_status_shows_hints(void);
int e_pane_cursor_says(FENSTER *top, char *out, size_t n);
#ifdef DEBUGGER
int e_d_stack_cursor_says(FENSTER *f, char *out, size_t n);
#endif

/*   we_menue.c   */
/* The `nm` of a dropdown that hangs from no menu-bar entry (the Alt-A
   assistant menu).  Such a dropdown has no neighbours for Left and Right to
   move to, and its rows advertise a prefix plus a letter rather than an
   Alt-letter, so the Alt form of a row letter is not one of its shortcuts. */
#define WPE_SUBMENU_NO_BAR_MENU (-1)
int WpeHandleMainmenu(int n, FENSTER *f);
int WpeHandleSubmenu(int xa, int ya, int xe, int ye,
                     int nm, OPTK *fopt, FENSTER *f);
int WpeHandleSubmenuFromPrefix(int xa, int ya, int xe, int ye,
                               int prefix, OPTK *fopt, FENSTER *f);
OPTK WpeFillSubmenuItem(char *t, int x, char o, int (*fkt)());
/* The columns a dropdown's box is drawn in: one narrower at each side on a
   graphical display (we_menus.c owns the geometry). */
int e_menu_box_inset(void);
/* A key typed with a menu open that the editor itself should take (a
   Run or Compile shortcut): 0 when it ran (we_edit.c). */
int e_menu_key_to_editor(FENSTER *f, int c);

/*   we_menus.c   */
/* Build the dropdowns of the bar for the editor @f, one MENU per entry of the
   bar; the caller gives them back with e_menu_free. */
MENU *e_menu_build(FENSTER *f, int *count);
void e_menu_free(MENU *menus, int count);
/* What the menus of the editor @f are a function of: the palette lists the
   commands for the same facts. */
WpeMenuFacts e_menu_facts(FENSTER *f);
/* Put the titles, columns and Alt letters of a bar into opt[], MENOPT and
   e_mn_men (a WpeBarComposition of we_menus.h). */
void e_menu_bar_from_heads(int composition);
/* The help line of the bar's entry @n, or E_MENU_HELP_BAR for the bar. */
#define E_MENU_HELP_BAR (-1)
char *e_menu_help_line(int n);

/*   we_mouse.c   */
#if  MOUSE
int e_m1_mouse(void);
int e_m2_mouse(int xa, int ya, int xe, int ye, OPTK *fopt);
int e_m3_mouse(void);
int e_er_mouse(int x, int y, int xx, int yy);
int e_msg_mouse(int x, int y, int x1, int x2, int yy);
int WpeMngMouseInFileManager(FENSTER *f);
int WpeFileManagerHintKey(FENSTER *f, int x, int y);
int WpeMouseInFileDirList(int k, int sw, FENSTER *f);
int fl_wnd_mouse(int sw, int k, FLWND *fw);
int e_lst_mouse(int x, int y, int n, int sw, int max, int nf);
void e_eck_mouse(FENSTER *f, int sw);
/* The part of a window a click is on (e_window_mouse_part). */
typedef enum
{
 E_MOUSE_PART_OTHER,       /* the frame, its buttons, or beside the window */
 E_MOUSE_PART_TEXT,
 E_MOUSE_PART_BAR_V,
 E_MOUSE_PART_BAR_H
} EMousePart;
#define E_HBAR_FIRST_COL 19      /* the column, from the window's left edge, of the horizontal bar's first arrow */
EMousePart e_window_mouse_part(const FENSTER *f);
void e_scroll_bar_mouse(FENSTER *f);
int e_edt_mouse(int c, FENSTER *f);
int e_click_modifiers(void);
int e_ccp_mouse(int c, FENSTER *f);
void e_cur_mouse(FENSTER *f);
int e_opt_ck_mouse(int xa, int ya, int md);
int e_opt_cw_mouse(int xa, int ya, int md);
int e_opt_bs_mouse(void);
void e_opt_eck_mouse(W_OPTSTR *o);
void e_opt_button_costs(W_OPTSTR *o, int sw);
void e_opt_view_reset(W_OPTSTR *o);
int wpe_fm_flopt(const FENSTER *f);
PIC *e_opt_drag_snapshot(W_OPTSTR *o);
void e_opt_box_follow(W_OPTSTR *o);
int e_opt_mouse(W_OPTSTR *o, int c);

int e_data_ein_mouse(FENSTER *f);
int e_opt_bs_mouse_1(void);
int e_opt_bs_mouse_2(void);
int e_opt_bs_mouse_3(void);
int e_opt_bs_mouse_ai(void);
int e_rahmen_mouse(FENSTER *f);
#endif

/*   we_optval.c   */
char *WpeStringToValue(const char *str);
char *WpeValueToString(const char *value);
int e_about_WE(FENSTER *f);
int e_clear_desk(FENSTER *f);
void e_mouse_tracking_enable(void);
void e_mouse_tracking_disable(void);
void e_t_mouse_tracking_pause(void);
void e_t_mouse_tracking_resume(void);
void e_mouse_flush(void);
/* The most bytes one key typed for a program becomes (the longest xterm
   sequence, "ESC [ 2 4 ; 5 ~", is seven). */
#define E_PTY_KEY_BYTES_MAX 8
/* Ctrl-A to Ctrl-Z are their control bytes. */
#define E_PTY_CTRL_FIRST 1
#define E_PTY_CTRL_LAST 26
int e_pty_key_bytes(int key, unsigned char *buf);
void e_pty_send_key(int fd, int key);
/* Who runs the program he types to in Messages, and so which keys it gets. */
#define E_TOLD_BY_DEBUGGER 0
#define E_TOLD_BY_RUN      1
void e_told_program_begin(int by);
void e_told_program_forget(void);
void e_told_program_key(int key);
int e_told_program_in_line(void);
void e_told_program_end(void);
int e_told_program_stays(FENSTER *f);
void e_told_program_say_ended(FENSTER *f);
int e_d_pty_type(int key);
int e_d_typed_ahead_key(int key);
void e_d_output_messages_opened(void);
void e_d_messages_asked_for(void);
void e_free_all_pics(ECNT *cn);
void e_repaint_desk_nopic(FENSTER *f);
void e_repaint_windows(FENSTER *f);
void e_relayout_windows(ECNT *cn, int old_scol, int old_slns);
void e_lsp_window_closing(FENSTER *f);
void e_lsp_after_save(FENSTER *f);
void e_msg_window_closing(FENSTER *f);
void e_d_stack_window_closing(FENSTER *f);
void e_position_messages_window(FENSTER *msg, ECNT *cn);
void e_position_ai_window(FENSTER *ai, ECNT *cn);
int e_strip_pair_moved_take(void);
int e_ai_chat_key(FENSTER *f, int c);
int e_ai_chat_focused(FENSTER *f);
int e_ai_chat_wheel(FENSTER *f, int c);
void wpe_ai_input_clicked(FENSTER *f);
void wpe_ai_pane_scrolled(FENSTER *f);
int wpe_ai_pane_bar_moves(FENSTER *f, int lines);
int wpe_ai_pane_row_lead(FENSTER *f, int y);   /* the cells of the pane's mark at the head of row y (we_ai.h) */
int e_ai_window_full(FENSTER *f, int n);
int e_ai_window_limited(const FENSTER *f);
int e_ai_options(FENSTER *f);
int e_repaint_desk(FENSTER *f);
int e_sys_info(FENSTER *f);
int e_ad_colors(FENSTER *f);
void e_pr_dif_colors(int sw, int xa, int ya, FENSTER *f, int sw2, int md);
void e_pr_x_col_kasten(int xa, int ya, int x, int y, FENSTER *f, int sw);
void e_pr_ed_beispiel(int xa, int ya, FENSTER *f, int sw, int md);
int e_opt_save(FENSTER *f);
int e_save_opt(FENSTER *f);
/** Can the provider profile @name be a line of the option file?  Return: 0 for one a save leaves out, or none. */
int e_opt_provider_fits(const char *name);
int e_opt_read(ECNT *cn);
/* The user's own option file (malloc'd), "" when its folder is too long. */
char *e_xdg_config_file_or_none(void);
/* Show the box that names the first option-file line the editor could not read. */
void e_opt_report_unreadable(ECNT *cn);
/* Show the box that says an option file was refused (a pipe, a device, a link
   in the folder the editor started in, a file over 1 MiB) and that the
   options come from the user's own file instead.  Nothing when none was. */
void e_opt_report_refused(ECNT *cn);
/* 0 when an option file had unreadable lines, so a save the user did not ask for must not rewrite it. */
int e_opt_autosave_allowed(void);
/* The one door for saves the user did not ask for (quit, start, first run, assistant switches). */
int e_opt_save_unasked(FENSTER *f);
/* The user ticked or cleared the assistant's switch himself: the next save
   writes the switch into his own file, whatever a project folder's says. */
void e_opt_ai_bit_clicked(ECNT *cn);
/* The user's own config (malloc'd, taken), read for the keys a start-folder
   xwperc may not set; NULL when the options come from the user's own file. */
void e_opt_use_user_file(char *path);
/* Say on the status line which keys the start-folder xwperc could not set. */
void e_opt_say_ignored_keys(ECNT *cn);
/* What e_opt_ignored_line gives: nothing, the long sentence, the short one, or a cut one. */
#define E_OPT_IGNORED_NONE  0
#define E_OPT_IGNORED_LONG  1
#define E_OPT_IGNORED_SHORT 2
#define E_OPT_IGNORED_CUT   3
int e_opt_ignored_line(char *buf, size_t n, int room);

/* The key style of one session (--keys, XWPE_KEYS) and the one place that
   decides which option bits a key style brings with it.  See we_opt.c. */
#define E_KEYS_ENV "XWPE_KEYS"
#define E_KEYS_OPTION "--keys"
#define E_KEYS_STYLE_NONE (-1)
#define E_KEYS_TEXT_BORLAND "borland"
#define E_KEYS_TEXT_MODERN "modern"
int e_keys_style_from_text(const char *text);
int e_keys_session_read(int argc, char **argv, const char **bad);
int e_keys_session_wanted(void);
void e_keys_session_apply(ECNT *cn);
int e_keys_edopt_for_file(const ECNT *cn);
int e_keys_preset(int edopt, int modern);
int e_keys_arg_takes_value(const char *arg);
void e_keys_migrate(ECNT *cn);
int e_keys_notice_wanted(void);
void e_keys_notice_shown(ECNT *cn);
int e_keys_ask_allowed(void);
void e_keys_first_run(ECNT *cn);
/* No option file: the configuration folder's path does not fit (optfile is
   ""); the status row says why the options were not read or not saved. */
#define E_OPT_NOT_READ  "Options not read"
#define E_OPT_NOT_SAVED "Options not saved"
int e_opt_file_missing(ECNT *cn);
/** Is an option file, or the folder it is in, one this user may not write?  Return: 1 when no save can work. */
int e_opt_file_locked(ECNT *cn);
int e_opt_say_file_missing(ECNT *cn, const char *what);
/* The program keys a start-folder xwperc sets, against the user's own. */
#define E_OPT_DEBUGGER_UNSET (-1)
struct e_s_prog;
const char *e_opt_start_folder(void);
void e_opt_note_launch_dir(const char *dir);
const char *e_opt_launch_dir(void);
const char *e_opt_own_print_cmd(ECNT *cn);
/* The user's own entry for a language, as it would be in force for the file
   @like is in force for (his own copy given its toolchain pick); the caller
   frees @out with e_prog_entry_free.  0, or -1 with @out zeroed. */
int e_opt_own_language_for(const char *language, const struct e_s_prog *like,
                           struct e_s_prog *out);
/* Whose a value of a language's entry in force is: his when it equals his own
   entry's (@base) or the built-in one's for the file, or he typed it or
   answered for it; the folder's otherwise.  @base NULL for a language only
   the folder knows. */
int e_opt_lang_value_from(const struct e_s_prog *base, const char *language,
                          const char *key, const char *value);
int e_opt_own_debugger(void);
/* Where a value in force came from, for a start plan (we_startplan.h). */
#define E_OPT_SCOPE_PROGRAMMING "Programming"
void e_opt_own_field_key(const char *scope, const char *key, char *out, size_t sz);
int e_opt_value_from(const char *scope, const char *key, const char *value);
void e_opt_value_typed(const char *scope, const char *key, const char *value);
void e_opt_value_typed_in(const char *scope, const char *key, const char *value,
                          const char *folder);
int e_opt_field_is_his(const char *scope, const char *key, const char *value,
                       const char *folder);
#define E_OPT_INCLUDE_PATH_KEY "IncludePath"
const char *e_opt_own_value(const char *key);
int e_opt_named_debugger(void);
void e_opt_debugger_chosen(int type);
/* The debugger a type starts, as the user knows it ("gdb", "pdb"). */
const char *e_deb_type_name(int type);
/* The longest text e_add_arguments hands back (its field's capacity) when the
   caller's buffer is roomy enough.  The field takes at most @size - 1 bytes,
   so a caller's buffer of any size is never written past. */
#define E_ARG_FIELD_MAX 128
int e_add_arguments(char *str, size_t size, const char *head, FENSTER *f, int n, int sw,
  struct dirfile **df);
/* The one way a dialog field's text leaves the dialog into a caller's buffer:
   0, or -1 (the buffer is then empty and the status row says the entry was
   too long) when it does not fit whole. */
int e_opt_field_take(W_OPTSTR *o, int k, char *dst, size_t size) WPE_FIELD_TAKE_RESULT;
/* e_add_arguments for a text of any length: opens with @opened (NULL: empty)
   and hands back what the user left there (free it), or NULL when he left with
   Esc or there is no memory. */
char *e_add_arguments_whole(const char *opened, const char *head, FENSTER *f, int n, int sw,
  struct dirfile **df);
/* Put another value into a field of a dialog that is open, whole.  Out of
   memory the field is left empty, never with a part of the value. */
void e_opt_field_show(W_O_WRSTR *w, const char *value);
/* As @wmx of e_add_wrstr: a setting of any length (a compiler or a loader line,
   a list, a pattern).  The field holds the value and always some thousand
   letters more.  Only for a field whose text is not copied into a fixed buffer. */
#define E_SETTING_FIELD_ROOM 0
W_O_TXTSTR **e_add_txtstr(int x, int y, char *txt, W_OPTSTR *o);
/* A text field.  @wmx: the bytes it takes when typed into.  A value longer than
   that is opened whole, with @wmx more to type in: a field never holds less
   than what it shows, so Ok never saves a part of a value. */
W_O_WRSTR **e_add_wrstr(int xt, int yt, int xw, int yw, int nw, int wmx,
  int nc, int sw, const char *header, char *txt, struct dirfile **df, W_OPTSTR *o);
W_O_NUMSTR **e_add_numstr(int xt, int yt, int xw, int yw, const WpeNumberType *type,
  int nc, int sw, char *header, int num, W_OPTSTR *o);
/* The owner of a number the user gives the editor (we_number.c). */
void e_number_defaults(ECNT *cn);
int e_number_store(ECNT *cn, const WpeNumberType *t, int value) WPE_NUMBER_RESULT;
int e_number_load(ECNT *cn, const WpeNumberType *t, const char *value);
void e_number_write(ECNT *cn, const WpeNumberType *t, FILE *fp);
void e_number_say_refused(ECNT *cn);
void e_number_field_init(W_O_NUMSTR *n, const WpeNumberType *type, int value);
int e_number_field_accept(W_O_NUMSTR *n, char *text, FENSTER *f) WPE_NUMBER_RESULT;
W_O_SSWSTR **e_add_sswstr(int x, int y, int nc, int sw, int num,
  char *header, W_OPTSTR *o);
W_O_SPSWSTR **e_add_spswstr(int n, int x, int y, int nc, int sw,
  char *header, W_OPTSTR *o);
W_O_PSWSTR **e_add_pswstr(int n, int x, int y, int nc, int sw, int num,
  char *header, W_OPTSTR *o);
int e_opt_set_button_header(W_O_BTTSTR *b, const char *text);
/* The branch drawn before a folder of the File Manager's tree, as text
   ("├──"), and where the folder's name starts in a row that begins with it. */
#define E_TREE_BRANCHES 5
const char *e_tree_branch(int which);
int e_tree_name_at(const char *row);
W_O_BTTSTR **e_add_bttstr(int x, int y, int nc, int sw, char *header,
  int (*fkt)(FENSTER *f), W_OPTSTR *o);
int freeostr(W_OPTSTR *o);
void e_opt_free_static(W_OPTSTR *o);
W_OPTSTR *e_init_opt_kst(FENSTER *f);
int e_opt_move(W_OPTSTR *o);
int e_get_sw_cmp(int xin, int yin, int x, int y, int xmin, int ymin, int c);
int e_get_opt_sw(int c, int x, int y, W_OPTSTR *o);
int e_opt_kst(W_OPTSTR *o);
int e_opt_text_set(W_OPTSTR *o, int index, const char *text);
void e_ini_probe_mode(void);
int e_opt_kst_message(W_OPTSTR *o);
int e_opt_kst_series(W_OPTSTR *o);
int e_edt_options(FENSTER *f);
int e_read_colors(FENSTER *f);
int e_ad_colors_md(FENSTER *f, int md);
int e_frb_x_menue(int sw, struct WpeBox *parent, FENSTER *f, int md);
void e_pr_x_col_kasten(int xa, int ya, int x, int y, FENSTER *f, int sw);

/*   we_wind.c   */
int e_error(char *text, int sw, FARBE *f);
int e_error_around(char *text, const char *path, int sw, FARBE *f);
int e_message(int sw, char *str, FENSTER *f);
int e_message_default_no(char *str, FENSTER *f);
int e_message_series(char *str, FENSTER *f);
/* The one box for a path the system or the read owner refused:
   "Cannot open <what> <path>: <reason>.", or "<What> not found: <path>." for
   a name that does not exist, at the path's own length.  The errno form is a
   line over the outcome form. */
void e_say_read_refused(FENSTER *f, const char *what, const char *path, const WpeReadOutcome *o);
void e_say_path_refused(FENSTER *f, const char *what, const char *path, int err);
/* A command a start-folder xwperc or a project file names, about to run. */
typedef struct {
 const char *folder;   /* the folder that holds that file                   */
 const char *source;   /* the file as the user knows it: "./xwperc", "p.prj" */
 const char *who;      /* the box's subject: "This folder's xwperc"         */
 const char *key;      /* the remembered answer's key (we_startcmd.h)        */
 const char *what;     /* what the command is: "C compiler", "debugger"      */
 const char *text;     /* the command as it would run                        */
 const char *own;      /* the user's own command, run by "Use mine"          */
} E_STARTCMD;
/* How the question names a start-folder xwperc. */
#define E_STARTCMD_XWPERC     "./xwperc"
#define E_STARTCMD_XWPERC_WHO "This folder's xwperc"
int e_startcmd_approve(FENSTER *f, const E_STARTCMD *c);
void e_startcmd_typed(const char *folder, const char *key, const char *text);
/* A start plan about to run (we_startplan.h): the box shows it, the store
   remembers the answer. */
struct WpeStartPlan;
typedef struct {
 const char *who;      /* the box's subject: "This folder's xwperc"            */
 const char *what;     /* what the plan starts: "C compiler", "project's build" */
 const char *shown;    /* the folder's command line, as the box shows it        */
 const char *own;      /* the user's own, as the box names it, or NULL          */
} E_STARTPLAN_SHOW;
int e_startplan_approve(FENSTER *f, struct WpeStartPlan *plan, const E_STARTPLAN_SHOW *show);
int e_startplan_approve_headed(FENSTER *f, struct WpeStartPlan *plan,
                               const E_STARTPLAN_SHOW *show, const char *heading);
/* An answer given at the key for what a build's end starts: @on around the
   question, and forgotten when the next build begins.  Kept only when the store
   could not take it. */
void e_startplan_ahead(int on);
void e_startplan_ahead_forget(void);
void e_startplan_say_not_removed(FENSTER *f, struct WpeStartPlan *plan, const char *path);
/* What e_build_record_say is asked to say about the record of what was built. */
#define E_BUILT_NOT_READ  1
#define E_BUILT_NOT_SAVED 2
void e_build_record_say(FENSTER *f, int what);
const char *e_build_record_text(int what);
void e_firstl(FENSTER *f, int sw);
int e_pr_filetype(FENSTER *f);
int e_window_eol_toggle(FENSTER *f);
int e_window_bom_toggle(FENSTER *f);
PIC *e_open_view(int xa, int ya, int xe, int ye, int col, int sw);
int e_close_view(PIC *pic, int sw);
void e_free_view(PIC **pp);
void e_invalidate_area(int xa, int ya, int xe, int ye);
void e_pr_line(int y, FENSTER *f);
/* A unit of a text row painted in its cells, or the row ending here: a
   control whose '^' falls on the window's last text column has no room for
   its letter, and the row stops rather than paint past the frame.  The unit
   is the row walker's (we_rowread.h). */
#define E_PR_ROW_ENDS (-1)
struct WpeRowUnit;
int e_pr_row_unit(FENSTER *f, int y, int j, const struct WpeRowUnit *u,
  int hidden, int frb);
/* The mark of an empty row (a breakpoint, the current line) and its one cell. */
int e_empty_row_mark(SCHIRM *s, int y, int breakpoint, int hollow, int rowlen);
void e_pr_empty_row_cell(int sx, int sy, int mark, int endmark, int ends_line);
void e_std_rahmen(int xa, int ya, int xe, int ye, const char *name, int sw,
  int frb, int fes);
int e_frame_title_room(int xa, int xe, int has_number);
void e_ed_rahmen(FENSTER *f, int sw);
void e_win_twin_titles_redraw(FENSTER *f, const char *name);
int e_schirm(FENSTER *f, int sw);
int e_size_move(FENSTER *f);
void e_window_placed_by_user(FENSTER *f);
PIC *e_std_kst(int xa, int ya, int xe, int ye, const char *name, int sw, int fr,
  int ft, int fes);
PIC *e_ed_kst(FENSTER *f, PIC *pic, int sw);
void e_move_window_recompose(FENSTER *f);
void e_window_end_install(void);/* How many names a window's copies are tried under: NAME.ASV, NAME.2.ASV, ... */
#define E_COPY_NAMES_MAX (MAXEDT + 1)
char *e_copy_path_numbered(FENSTER *f, const char *suffix, int n);
int e_window_has_unsaved_work(const FENSTER *f);
/* Why a window is not written with the others: it has no name, or an earlier
   window of the same pass holds the same file (e_save_blocked). */
#define E_BLOCK_NONE     0
#define E_BLOCK_NO_NAME  1
#define E_BLOCK_CHANGED  2
void e_close_say_save_first(FENSTER *f);
int e_save_blocked(const FENSTER *f);
void e_save_blocked_say(ECNT *cn, FENSTER *f, int why);
void e_switch_window(int num, FENSTER *f);
int e_ed_zoom(FENSTER *f);
int e_ed_cascade(FENSTER *f);
int e_ed_tile(FENSTER *f);
int e_ed_next(FENSTER *f);
int e_ed_prev(FENSTER *f);
PIC *e_change_pic(int xa, int ya, int xe, int ye, PIC *pic, int sw, int frb);
struct dirfile *e_add_df(char *str, struct dirfile *df);
int e_schr_nchar_wsv(char *str, int x, int y, int n, int max, int col,
  int csw);
int e_schr_lst_wsv(char *str, int xa, int ya, int n, int strlen, int ft,
  int fz, struct dirfile **df, FENSTER *f, WpeFieldMemory *m);
int e_rep_win_tree(ECNT *cn);
void e_window_show_written(FENSTER *f);
int e_window_covered(FENSTER *f);
int e_window_behind(FENSTER *f);
int e_window_hidden(FENSTER *f);
int e_opt_sec_box(int xa, int ya, int num, OPTK *opt, FENSTER *f, int sw);
int e_close_buffer(BUFFER *b);
int e_list_all_win(FENSTER *f);
/* The palette, quick open and the key-codes view (we_cmdpal.c). */
int e_palette_commands(FENSTER *f);
int e_quick_open(FENSTER *f);
int e_palette_symbols(FENSTER *f);
int e_key_codes(FENSTER *f);
/* Hand every reader the key as the display decoded it (the key-codes view). */
void e_key_fold_hold(int on);
int e_user_screen(FENSTER *f);   /* Alt-F5 Borland User Screen (console) */


#ifdef UNIX

/*   we_unix.c   */
int e_abs_refr(void);
void e_refresh_area(int x, int y, int width, int height);
void WpeNullFunction(void);
int WpeZeroFunction();
int e_tast_sim(int c);
void e_err_save(void);
void e_err_save_ahead(const FENSTER *saving, long ms);
int e_emergency_save_running(void);
int e_error_notice(char *text, int sw, FARBE *f);
/* The kind of a kept notice that comes back as the Ok box of e_message (its
   words wrap); the kinds below it are e_error's @sw. */
#define E_NOTICE_OK_BOX 100
/* The @sw of e_error that titles its box "Message": what a kept Ok notice is
   shown as, by the box nobody asked for. */
#define E_NOTICE_MESSAGE_SW (-1)
void e_exit_reason_set(const char *text);
void e_exit_status_force(int n);
void e_notices_show(void);
int wpe_end_requested(void);
void wpe_end_serve(void);
int wpe_end_wake_fd(void);
void wpe_test_deaf_wait(void);
void e_display_lost(const char *what, const char *why);
void e_display_lost_unapplied(int keys);
void e_display_lost_exit(void);
void e_exit(int n);
char *e_mkfilepath(char *dr, char *fn, char *fl, size_t n);
int e_compstr(char *a, char *b);
struct dirfile *e_find_files(char *sufile, int sw, WpeFileLooks *looks);
struct dirfile *e_find_dir(char *sufile, int sw);
/* Room for one row of the file manager's list: the mode, a name of up to
   WPE_NAME_MAX bytes, the size and the date. */
#define E_FILE_INFO_ROW_SIZE (WPE_NAME_SIZE + 64)
/* The name column of a File Manager row: at least 13 cells, as wide as the
   longest name of the list, at most 22 (the list shows 30 cells of a row once
   scrolled past its mode, so the size stays in view beside the name); a
   longer name is cut in its middle with "...", and the marked row's whole name
   is on the status row. */
#define E_FILE_INFO_NAME_CELLS 13
#define E_FILE_INFO_WIDEST_CELLS 22
int e_file_info_name_cells(char **names, int n);
char *e_file_info(const WpeFileLook *look, char *filen, char *str, size_t size, int *num, int sw, int column);
void ini_repaint(ECNT *cn);
void end_repaint(void);
int e_frb_t_menue(int sw, struct WpeBox *parent, FENSTER *f, int md);
void e_pr_t_col_kasten(int xa, int ya, int x, int y, FENSTER *f, int sw);
int e_ini_unix(int *argc, char **argv);
int e_recover(ECNT *cn);
int e_ini_schirm(int argc, char **argv);

extern int (*fk_u_locate)(int x, int y);
extern int (*fk_u_cursor)(int x);
/* Whether the display shows its text cursor now (the last fk_cursor); a
   display that draws no cursor of its own says 1. */
extern int (*fk_u_cursor_shown)(void);
extern int (*fk_u_putchar)(int c);
extern int (*u_bioskey)(void);
extern int (*e_frb_u_menue)(int sw, struct WpeBox *parent, FENSTER *f, int md);
extern COLOR (*e_s_u_clr)(int f, int b);
extern COLOR (*e_n_u_clr)(int fb);
extern void (*e_pr_u_col_kasten)(int xa, int ya, int x, 
					int y, FENSTER *f, int sw);
extern int (*fk_mouse)(int g[]);
/* Pointer grab, one implementation per backend (the Kruse function-pointer
   table).  fk_u_grab_pointer(on): begin (1) / end (0) an exclusive pointer
   grab for the duration of a held button (we_hold.h; the slot also tells the
   terminal and the console a hold is running, and a display what to forget
   at its end) -- X11 uses XGrabPointer, Wayland relies on its implicit button
   grab (no-op), the terminal has no pointer to grab (no-op). */
extern int (*fk_u_grab_pointer)(int on);
extern int (*e_u_refresh)(void);
extern int (*e_u_getch)(void);
extern int (*e_u_sys_ini)(void);
extern int (*e_u_sys_end)(void);
extern void (*WpeMouseChangeShape)(WpeMouseShape new_shape);
extern void (*WpeMouseRestoreShape)(void);
extern int (*e_u_d_switch_out)(int sw);
extern int (*e_u_switch_screen)(int sw);
extern int (*e_u_deb_out)(FENSTER *f);
/* The colour the display paints for palette index 0..15, as the user sees
   it: fills rgb[0..2] with red, green and blue (0..255) and returns 1.  The
   User Screen maps a program's colours onto the nearest of these sixteen.
   Returns 0 when the display has no fixed palette (a terminal paints with
   the colours the user configured in it), so the caller keeps its own. */
extern int (*e_u_palette_rgb)(int idx, unsigned char rgb[3]);
int e_palette_rgb_unknown(int idx, unsigned char rgb[3]);
/* What the display's keyboard reader saw of the last key, before any table
   turned it into a code: the bytes a terminal sent, or the keysym and the
   modifiers a graphical display got, and which keyboard protocol the terminal
   said it speaks.  Both are one line of text, empty when the display does not
   know.  Only the key-codes view reads it. */
#define WPE_KEY_FACTS_MAX 112
typedef struct {
 char raw[WPE_KEY_FACTS_MAX];
 char protocol[WPE_KEY_FACTS_MAX];
} WpeKeyFacts;
extern void (*e_u_key_facts)(WpeKeyFacts *facts);
void e_key_facts_unknown(WpeKeyFacts *facts);
extern void (*e_u_serve_display)(void);
/* Give the editor's window the keyboard and leave the stacking alone: after
   a debug start the user types into the editor while the debugger's own
   terminal stays in view.  The terminal already has the keyboard. */
extern void (*e_u_focus_editor)(void);
/* Bring the editor's window to the front and give it the keyboard: a debug
   stop the user has to see.  The terminal has nothing to raise. */
extern void (*e_u_raise_editor)(void);
/* A command the user watches run (File > Shell, Execute, a script, an
   install line): its start plan, judged and answered, and the words of the
   one step to run, or NULL for the plan's own words. */
int e_shell_run(struct WpeStartPlan *plan, char *const argv[]);
int e_t_system(struct WpeStartPlan *plan);
int e_t_keyboard_fd(void);
/* The display's reset of the screen at the size in use: forget the cursor,
   blank the grid's planes (wpe_grid_wipe) and fit the display's own buffer.
   It allocates nothing for the grid, so it has no result to ignore. */
extern void (*e_u_screen_reset)(void);
/* The editor's side of the grid owner (we_grid_desk.c). */
WpeGridTake e_screen_take(int cols, int rows, int *old_cols, int *old_rows);
int e_screen_start(int cols, int rows);
void e_screen_say_pending(void);
extern int (*e_u_s_sys_end)(void);
extern int (*e_u_s_sys_ini)(void);
extern void (*e_u_setlastpic)(PIC *pic);
/* The display's repaint of the desk after it took a new grid size; called
   only by the layout owner's walk (we_layout.c). */
extern void (*e_u_repaint_resized)(void);
extern int (*e_u_system)(struct WpeStartPlan *plan);
/* The key the user typed, taken without waiting: the first one for
   WPE_PAINT_ANY_KEY, else only @want, the others left queued.  0 for none. */
extern int (*e_u_key_take)(int want);
/* A size the display only noted (a window system's configure), taken and
   the desk laid out for it; for a loop that reads no keys.  1 when the desk
   was laid out, 0 for none.  NULL on the terminal, whose decoder takes its
   size inside every read. */
extern int (*e_u_take_resize)(void);
/* One blocking read that serves nothing and draws nothing, for the wait
   while the screen is handed to a command; NULL where no display waits so
   (X11, Wayland: the command has a window of its own). */
extern int (*e_u_handed_key)(void);
/* The display's part of "a question is answered only by a key pressed after
   it was shown": let what the editor sent finish, then drop every key and
   click typed before, setting *pasted when pasted text went.  Returns how
   many key and button presses went.  Called only by the screen owner's
   desk entry (e_paint_settle_and_drop); every display assigns it. */
extern int (*e_u_type_ahead_drop)(int *pasted);
/* The display's part of a waiting box that keeps what was typed before it
   (wpe_paint_keys_hold): let what the editor sent finish, and take the next
   thing typed, without waiting, as one of the WPE_TYPED_* kinds (we_paint.h);
   for a key *key is its code, and a click's e_mouse is as the display's own
   reader leaves it.  Called only by the screen owner's
   desk entries (e_paint_settle_typed, e_paint_typed_take); every display
   assigns both. */
extern void (*e_u_type_ahead_settle)(void);
extern int (*e_u_typed_take)(int *key);
/* The same take, for a look at the keys of a running work (we_cancel.c): a
   half arrived key is left with the decoder to be ended by its own deadline,
   never given up as an Esc because the look was early.  Every display
   assigns it; where there is nothing to leave, it is the typed take. */
extern int (*e_u_typed_look)(int *key);
/* How many milliseconds until a key that has only half arrived is given up
   and read as it is (an Esc that may begin an arrow); 0 when none has.
   Assigned by the terminal only: a window system reports whole keys. */
extern int (*e_u_half_key_ms)(void);
/* The window displays' answer to "is this key still the one the user holds?":
   0 when it is not held down (let go, or another key), else the number of the
   press that began the hold, so a repeat of a held key has the same number and
   a new press a new one.  The terminal has none: it tells a held key by its
   series (e_paint_wait_input). */
extern unsigned long (*e_u_key_hold)(int key);
/* The console's part of a kept paste, called by the giving-back door only:
   WPE_PASTE_BACK_* says which state the readers of the paste flag see for
   the key now given back, or that the paste's end is reached (the hook runs,
   and WPE_PASTE_END is returned when a reader asked for it).  Assigned by the
   console only: a paste is plain keys on X11 and Wayland. */
extern int (*e_u_paste_given_back)(int state);
/* The plain text of the paste that streams which has already arrived, taken
   at once: up to @room bytes of whole characters into @out, how many are
   returned.  Line ends, Tabs, control bytes and every key stay for the key
   reader.  Assigned by the console only; NULL elsewhere. */
extern int (*e_u_paste_text_take)(unsigned char *out, int room);
/* Bytes of the keyboard the editor has read and not yet taken: keys that wait
   although the system says nothing is there.  NULL where it reads no ahead. */
extern int (*e_u_keys_read_ahead)(void);
/* Whether a paste is streaming as the console's decoder sees it (we_term.c),
   0 on the display that has no such decoder. */
int e_t_paste_decoding(void);
extern void (*WpeDisplayEnd)(void);
/* The display's answer to a signal that ends the editor at once: give the
   terminal back, in a way a signal handler may run (write and tcsetattr
   only).  A display with no terminal does nothing; the slot starts as
   nothing, so a signal that comes before a display is chosen touches no
   terminal. */
extern void (*WpeDisplayReleaseFromHandler)(void);
void e_t_wait_for_enter_on_raw_terminal(void);

#if defined(NEWSTYLE) && !defined(NO_XWINDOWS)
int e_make_xrect(int xa, int ya, int xe, int ye, int sw);
int e_make_xrect_abs(int xa, int ya, int xe, int ye, int sw);
void e_drop_outlines(int x, int y, int cells);
#else
#define e_drop_outlines(x,y,cells)
#define e_make_xrect(a,b,c,d,e)
#define e_make_xrect_abs(a,b,c,d,e)
#endif
#endif

#ifdef PROG
#include "progr.h"
#include "WeProg.h"
int e_d_pane_takes_key(FENSTER *f, int c);
#endif

#ifdef DEBUGGER
int e_deb_inp(FENSTER *f);
int e_d_quit_basic(FENSTER *f);
int e_d_quit(FENSTER *f);
/* The debugger commands as a user runs them: with no session each says
   "No debug session" on the status row (the menu and Ctrl-G call these).
   A command that needs the program itself asks e_d_say_no_program, which
   also lets a session on its way through: it will have a program. */
int e_d_say_no_session(FENSTER *f);
int e_d_say_no_program(FENSTER *f);
int e_d_session_runs(void);
int e_d_compile_busy(void);
int e_d_quit_entry(FENSTER *f);
int e_d_pause_command(FENSTER *f);
int e_d_run_action(FENSTER *f, int action, int from_key);
int e_edit_watches_command(FENSTER *f);
int e_delete_watches_command(FENSTER *f);
int e_remove_all_watches_command(FENSTER *f);
int e_d_add_watch(char *str, size_t size, FENSTER *f, const char *title);
int e_remove_all_watches(FENSTER *f);
int e_make_watches(FENSTER *f);
int e_edit_watches(FENSTER *f);
int e_delete_watches(FENSTER *f);
int e_d_p_watches(FENSTER *f, int sw);
int e_deb_stack(FENSTER *f);
int e_d_p_stack(FENSTER *f, int sw);
int e_make_stack(FENSTER *f);
int e_breakpoint(FENSTER *f);
int e_remove_breakpoints(FENSTER *f);
int e_make_breakpoint(FENSTER *f, int sw);
int e_mk_brk_main(FENSTER *f, int sw);
int e_codepoint_to_utf8(int cp, unsigned char *out);
int e_exec_deb(FENSTER *f, const char *prog);
int e_start_debug(FENSTER *f);
int e_run_debug(FENSTER *f);
int e_d_start_busy(void);
int e_d_start_cancel(void);
int e_d_build_starts_session(void);
/* Is the start's end already on its way (Esc asked for it, the debugger not
   gone yet), and did the debugger answer behind a box so that the session's
   start waits for the key loop?  Both are asked by the key's owner
   (we_cancel.c). */
int e_d_start_ending(void);
int e_d_start_result_held(void);
int e_scala_setup_busy_any(void);
void e_scala_setup_cancel(void);
int e_d_compile_busy(void);
void e_d_compile_cancel(void);
void e_d_end_at_exit(void);
int e_d_answer_busy(void);
void e_d_answer_cancel(void);
int e_lsp_answer_busy(void);
void e_lsp_answer_cancel(void);
int e_d_bsp_busy(void);
void e_d_bsp_cancel(void);
void e_d_run_flush_live_sync(void);
int e_d_run_takes_typed_text(void);
int e_d_line_goes_on(void);
int e_deb_run(FENSTER *f);
int e_deb_trace(FENSTER *f);
int e_deb_next(FENSTER *f);
int e_d_goto_cursor(FENSTER *f);
int e_d_finish_func(FENSTER *f);
int e_d_pause(FENSTER *f);
int e_d_program_runs(void);
int e_deb_options(FENSTER *f);
int e_d_step_next(FENSTER *f, int sw);
int e_make_line_num(char *str, char *file);
int e_make_line_num2(const char *str, char *file);
int e_d_goto_break(char *file, int line, FENSTER *f);
int e_d_goto_source(char *file, int line, FENSTER *f);
int e_d_is_watch(int c, FENSTER *f);
int e_d_session_runs(void);
int e_d_brk_drawn_hollow(const FENSTER *f, int line);
const char *e_d_brk_project_name(const char *file);
char *e_prj_dir(void);
char *e_prj_path(void);
int e_bar_offers_goto_cursor(FENSTER *f);
int e_debug_switch(FENSTER *f, int c);
int e_d_putchar(int c);
int e_test_command(const char *str);

/**** functions for breakpoints resyncing, reloading etc ****/
int e_brk_schirm(FENSTER *f);
void e_d_brk_rows_of_lines(FENSTER *f);
void e_d_brk_window_closing(FENSTER *f);
void e_d_brk_window_renamed(FENSTER *f, const char *old_path);
int e_d_brk_line_of_text(int i);
void e_d_built_for_build(ECNT *cn);
int e_d_reinit_brks(FENSTER *f,char * prj);

/**** for reloading watches ****/
int e_d_reinit_watches(FENSTER *f,char * prj);

#endif

/* we_gpm.c */
#ifdef HAVE_LIBGPM
int WpeGpmMouseInit(void);
int WpeGpmMouse(int *g);
int WpeGpmGrabPointer(int on);
EHoldWake WpeGpmHoldWait(int bound_ms);
/* we_term.c, for the console mouse's hold wait */
int WpeTermGpmWatched(void);
int WpeTermHoldWalkRan(void);
#endif

/* we_term.c: a key read ahead or waiting in the terminal */
int WpeTermKeyWaiting(void);

/* WeLinux.c: defined where configure found the Linux console ioctls
   (WPE_HAS_LINUX_CONSOLE); a caller asks the same fact before it calls. */
int WpeLinuxBioskey(void);
int WpeLinuxIsConsole(void);

extern char *e_msg[];
extern char e_we_sw;

#endif

