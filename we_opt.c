/* we_opt.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "messages.h"
#include "edit.h"
#include "WeExpArr.h"
#include "we_ai.h"        /* AI backend config keys (guarded by WPE_AI) */
#ifdef WPE_AI
#include "we_contain.h"   /* AIContain, AIContainEnv, AIHostEnv, AIHostRead, AIHostWrite */
#endif
#include "we_lineend.h"
#include "we_rowkey.h"
#include "we_testdump.h"
#include "we_startcmd.h"
#include "we_startplan.h"
#include "we_paint.h"
#include "we_layout.h"
#include "we_grid.h"
#include "we_menus.h"
#include "we_fmt.h"       /* the owner of a sentence written into storage */
#include "we_fit.h"       /* the owner of a text wider than its cells */
#include "we_shown.h"     /* wpe_shown_cluster: the characters of a text and the cells they take */
#include "we_askkey.h"    /* what a key does at a question */
#include "we_optkeys.h"  /* the keys a start folder may not set; OPT_SECTION_PROGRAMMING */
#include "we_optline.h"   /* the one owner of a text value written as a line */
#include "we_child.h"     /* wpe_child_process_exists: is the editor that left a side file gone */
#include "we_testseam.h"  /* a test may refuse the Nth dialog's box */
#include "we_winkind.h"   /* e_window_file_name: the file a window shows */
#include "we_read.h"      /* wpe_read_real_name: where a project really is */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/stat.h>

int WpeReadGeneral(ECNT *cn, char *section, char *option, char *value);
int WpeWriteGeneral(ECNT *cn, char *section, FILE *opt_file);
int WpeReadColor(ECNT *cn, char *section, char *option, char *value);
int WpeWriteColor(ECNT *cn, char *section, FILE *opt_file);
int WpeReadProgramming(ECNT *cn, char *section, char *option, char *value);
int WpeWriteProgramming(ECNT *cn, char *section, FILE *opt_file);
int WpeReadLanguage(ECNT *cn, char *section, char *option, char *value);
int WpeWriteLanguage(ECNT *cn, char *section, FILE *opt_file);

/* THE RULE of the two switches that let the assistant act or read: the
   assistant's bit in Options2 and AIProjectInstructions.  The user's own file
   decides them, in every folder.  A project folder's xwperc can only say no to
   them, for the time he is in that folder, and nothing of a folder is ever
   written into his file or taken for his word: a folder's line that would turn
   either on is set aside (and named once on the status row), a folder's "no"
   is in force there and is not saved into his own file, and a switch he
   changes himself (the Enable box of Options > AI) goes into his own file.
   Every judgement below is this rule and nothing else. */
static struct {
 int options2;          /* his Options2, -1 when his file has none */
 int scope;             /* his AIProjectInstructions as a scope, -1 when his file has none */
 int folder_no_bit;     /* the folder cleared the bit he has set: his yes is not applied */
 int folder_no_scope;   /* the folder said "off" where he has more: that stays */
 int folder_on_bit;     /* the folder wanted the bit on, he has it off: set aside */
 int clicked;           /* he changed the bit himself in this session */
 int click_bit;         /* ... to this */
} e_opt_own_say = {-1, -1, 0, 0, 0, 0, 0};

static int e_opt_option_number(const char *value);
static const char *e_opt_value_of_key(const char *line, const char *key);

/** e_opt_ai_bit_clicked - See edit.h. */
void e_opt_ai_bit_clicked(ECNT *cn)
{
 e_opt_own_say.clicked = 1;
 e_opt_own_say.click_bit = (cn->edopt & ED_AI_ENABLE) != 0;
}

/* The save in progress: the file as it was and the settings it could not
   take (see we_optline.h).  Every text value of the option file is written
   through e_opt_put_text, e_opt_put_name or e_opt_put_extra. */
static WpeOptLineW e_opt_w;

/** A tab is part of a command line or a path, so a text key may hold one. */
#define E_OPT_TAB_OK 1
/** A name (a model, a provider) holds no tab. */
#define E_OPT_TAB_NO 0

/**
 * e_opt_put_text - Write a text setting as a line of the option file.
 * @fp: the file; @key: the setting; @value: its text.
 *
 * What the user gets: a value that cannot be one line (it holds a line break
 * or another control byte) never becomes a setting of its own; the file keeps
 * the setting's earlier value and the save says so.
 */
static void e_opt_put_text(FILE *fp, const char *key, const char *value)
{
 (void)wpe_optline_put(&e_opt_w, fp, key, value, E_OPT_TAB_OK);
}

#ifdef WPE_AI
/**
 * e_opt_put_name - Write a name (model, provider) as a line of the option file.
 * @fp: the file; @key: the setting; @value: the name.
 */
static void e_opt_put_name(FILE *fp, const char *key, const char *value)
{
 (void)wpe_optline_put(&e_opt_w, fp, key, value, E_OPT_TAB_NO);
}
#endif

/**
 * e_opt_put_extra - Write one of several lines of the same key.
 * @fp: the file; @key: the setting; @value: this line's text.
 */
static void e_opt_put_extra(FILE *fp, const char *key, const char *value)
{
 (void)wpe_optline_put_extra(&e_opt_w, fp, key, value, E_OPT_TAB_OK);
}

/**
 * e_opt_put_key_char - Write a one-character setting (a language's hot key).
 * @fp: the file; @key: the setting; @c: the character.
 */
static void e_opt_put_key_char(FILE *fp, const char *key, char c)
{
 char text[2] = {c, '\0'};

 e_opt_put_text(fp, key, text);
}

#define E_HLP_NUM 26
char *e_hlp_str[E_HLP_NUM];

extern char *info_file;
#ifdef DEBUGGER
extern int e_deb_type;
extern int e_dap_adapter;
#endif
extern FARBE *u_fb, *x_fb;

#define OPTION_SECTIONS 4
#define OPT_SECTION_COLOR       "Color"
#define OPT_SECTION_LANGUAGE    "Language"

WpeOptionSection WpeSectionRead[] = {
 {OPT_SECTION_GENERAL, WpeReadGeneral},
 {OPT_SECTION_COLOR, WpeReadColor},
 {OPT_SECTION_PROGRAMMING, WpeReadProgramming},
 {OPT_SECTION_LANGUAGE, WpeReadLanguage}
};

/**
 * e_opt_section_is - Does the reader of section @name take the lines under @section?
 * @section: the name a "[...]" line gave; @name: a section of the table.
 * Return: 1 when @section begins with @name.
 *
 * The one rule that says which section a line is in: the reader takes
 * "[General]", "[Generals]" and "[General/x]" alike, so every judgement of a
 * line (the folder's say on the assistant's switches, the user's own file,
 * what is written back) asks here and never compares a name by itself.
 */
static int e_opt_section_is(const char *section, const char *name)
{
 return strncmp(section, name, strlen(name)) == 0;
}

/* How e_opt_read_file takes the keys of one file. */
#define E_OPT_READ_ALL       0   /* every key: the user's own file, or one named by -sf */
#define E_OPT_READ_SHARED    1   /* a start-folder xwperc: every key but the user-only ones */
#define E_OPT_READ_USER_ONLY 2   /* the user's own file, for the user-only keys only        */

/* Room for the names of the keys a start-folder xwperc tried to set. */
#define E_OPT_IGNORED_MAX 400

/* The user-only keys the start-folder xwperc named, for the status line. */
static char e_opt_ignored_keys[E_OPT_IGNORED_MAX];

/* The user's own config file, when the options come from a start-folder
   xwperc; NULL when they come from the user's own file already. */
static char *e_opt_user_file;

/* What the status line says when a start-folder xwperc named user-only keys. */
#define E_OPT_IGNORED_FMT "./xwperc may not set (only your own config may): %s"
#define E_OPT_IGNORED_SHORT_FMT "./xwperc may not set: %s"
#define E_OPT_IGNORED_LINE_MAX (E_OPT_IGNORED_MAX + 80)

/* What the box says when a start-folder xwperc names a project outside its folder. */
#define E_OPT_PROJECT_REFUSED_FMT \
 "./xwperc names the project\n%s\nwhich is outside this folder.\nIt was not opened.\n" \
 "If you trust it, open it with Project > Open Project."

/* And when nobody can tell where it is, because its folder does not answer. */
#define E_OPT_PROJECT_SILENT_FMT \
 "./xwperc names the project\n%s\nwhose folder is not answering.\nIt was not opened.\n" \
 "When the folder answers again, open it with Project > Open Project."

/* What the box says when the start folder's xwperc is a link and the options
   were not written through it. */
#define E_OPT_LINK_REFUSED_FMT \
 "%s is a link, so the options were not saved there.\n" \
 "Options > Save lets you give another file name."

/* The longest print command of a folder that counts as read when the user
   edits it in Options > Editor: of a longer one he saw only a part. */
#define E_OPT_PRINT_SEEN_MAX 128

/* Set by e_opt_read when the xwperc of the folder the editor was started in
   is the user's own file (started from ~/.config/xwpe, or from ~/.xwpe after
   a migration that left the old file in use): it may be a link a dotfiles
   manager made, and is followed when saved.  Cleared on every read. */
static int e_opt_start_is_users_own;

/* The start-folder xwperc the options come from, and the folder that holds
   it; NULL when the options come from the user's own file. */
static char *e_opt_folder_file;
static char *e_opt_folder_dir;

/* The program keys as the user's own config, or the built-in default, sets
   them, kept while a start-folder xwperc sets the ones in force: "Use mine"
   runs these. */
static char *e_opt_own_print;
static int e_opt_own_deb = E_OPT_DEBUGGER_UNSET;
static struct e_s_prog **e_opt_own_lang;
static int e_opt_own_nlang;
/* The built-in entries as they stood before any option file was read: a
   value that is the built-in one is the user's too, so a folder that
   repeats a default asks nothing even when his own file changed it. */
static struct e_s_prog **e_opt_built_lang;
static int e_opt_built_nlang;

/* The debugger the start-folder xwperc names, or E_OPT_DEBUGGER_UNSET. */
static int e_opt_named_deb = E_OPT_DEBUGGER_UNSET;

/* The [Programming] keys a start plan compares with the user's own: where
   the build writes, what Run and Make are handed, which project is built,
   where headers are looked for.  His own value, or the built-in one, is
   kept for each while a start-folder xwperc sets the one in force. */
static const char *const e_opt_own_prog_keys[] = {
 "Exedir", "Arguments", "Project", "IncludePath", NULL
};
#define E_OPT_OWN_PROG_KEYS 4
static char *e_opt_own_prog[E_OPT_OWN_PROG_KEYS];

/* The answers' key of one value the user counts as his: "own/<scope>/<key>",
   the scope being a language or "Programming". */
#define E_OPT_OWN_FIELD_FMT "own/%s/%s"

/* What the status line says when the user's own config could not take the
   keys a save moved out of the start-folder xwperc. */
#define E_OPT_MOVE_FAILED_FMT "could not write your own config %s: its assistant settings were not saved"

/* The About box: its frame, and the column its text is centred on (the
   frame's width less one, as it was drawn since 1.5.30a). */
#define E_ABOUT_W        55
#define E_ABOUT_H        18
#define E_ABOUT_CENTRE_W (E_ABOUT_W - 1)

/* The System Info box: it keeps this many columns to either side, is never
   narrower than E_SYS_INFO_MIN_W, and its values start E_SYS_INFO_VALUE_COL
   columns in with E_SYS_INFO_VALUE_ROOM columns of the frame left of them. */
#define E_SYS_INFO_SIDE        4
#define E_SYS_INFO_MIN_W       41
#define E_SYS_INFO_VALUE_COL   23
#define E_SYS_INFO_VALUE_ROOM  24
/* Rows of frame and blanks around the System Info lines. */
#define E_SYS_INFO_FIXED_ROWS  7
/* The longest line an information box cuts to fit, in bytes and in cells. */
#define E_INFO_LINE_MAX        512
#define E_INFO_LINE_CELLS      200

/**
 * e_info_chunk_bytes - The bytes of the longest start of @str that takes at
 * most @cells cells, ends on a whole character and fits @max bytes.
 *
 * A wide letter takes two cells and a letter with its marks one, so a line of
 * an information box is counted by the cells it draws and never cut inside a
 * character.  At least one character is returned, so a text always goes on.
 */
static int e_info_chunk_bytes(const char *str, int cells, int max)
{
 int at = 0, used = 0;

 while (str[at] != '\0')
 {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)str + at, WPE_SHOWN_UNIT_READ);

  if (at > 0 && (used + u.cells > cells || at + u.bytes > max))
   break;
  used += u.cells;
  at += u.bytes;
 }
 return(at);
}

/* How many rows the lines of the information box that is up are scrolled, and how many rows they take in all. */
static int e_info_scroll;
static int e_info_total;

/**
 * e_info_line - Print one line of an information box, cut at its frame.
 * @box: the open box; @dx: @dy: the line's place from the box's corner;
 * @text: what to print; @col: its colour.
 *
 * A screen too small for the box clips it; a line that would run through
 * the frame, or below it, is cut or left out, so the frame stays clean and
 * nothing is written past the box.
 */
static void e_info_line(WpeBox *box, int dx, int dy, const char *text, int col)
{
 char cut[WPE_FIT_SIZE(E_INFO_LINE_CELLS)];
 int x = box->at.bx_left + dx;
 int y = box->at.bx_top + dy - e_info_scroll;
 int room = box->at.bx_right - x;

 if (dy + 1 > e_info_total)
  e_info_total = dy + 1;
 if (dy - e_info_scroll < 1 || y >= box->at.bx_bottom || room <= 0)
  return;
 if (room > E_INFO_LINE_CELLS)
  room = E_INFO_LINE_CELLS;
 if (wpe_fit_cells(text) > room)
 {
  wpe_fit_start(cut, sizeof cut, text, room);
  text = cut;
 }
 e_pr_str(x, y, (char *)text, col, 0, 0, 0, 0);
}

/**
 * e_info_redraw - Draw an information box again where it stands, giving its old background back first.
 * @box: the open box.
 *
 * What the user gets: a box scrolled or made larger leaves the text as it was when it goes: the new
 * background is saved from the desk and not from the screen with the old box on it.
 */
static void e_info_redraw(WpeBox *box)
{
 if (box->pic != NULL)
  e_close_view(box->pic, 1);
 box->pic = NULL;
 wpe_box_redraw(box);
}

/**
 * e_info_rebound - Take the scroll of an information box back to what its size allows.
 * @box: the open box, placed again.
 *
 * What the user gets: a box made larger while it was scrolled shows its lines from the top, not its last
 * ones under empty rows.
 */
static void e_info_rebound(WpeBox *box)
{
 int visible = box->at.bx_bottom - box->at.bx_top - 1;
 int most = e_info_total - 1 - visible;

 if (most < 0)
  most = 0;
 if (e_info_scroll > most)
 {
  e_info_scroll = most;
  e_info_redraw(box);
 }
}

/**
 * e_info_scrolled - Scroll the lines of an information box the screen cuts, when the key asks for it.
 * @box: the open box; @c: the key.
 * Return: 1 when @c was a scroll key (Up, Down, PgUp, PgDn or the wheel) of a box with more lines than it
 * shows, whether or not the lines moved; else 0.
 *
 * What the user gets: About and System Information can be read to the end on a small screen.
 */
static int e_info_scrolled(WpeBox *box, int c)
{
 int visible = box->at.bx_bottom - box->at.bx_top - 1;
 int most = e_info_total - 1 - visible;
 int step = visible > 1 ? visible - 1 : 1;
 int want = e_info_scroll;

 if (most <= 0)
  return(0);
 if (c == CUP || c == WPE_SCROLL_UP)
  want--;
 else if (c == CDO || c == WPE_SCROLL_DOWN)
  want++;
 else if (c == BUP)
  want -= step;
 else if (c == BDO)
  want += step;
 else
  return(0);
 want = want < 0 ? 0 : (want > most ? most : want);
 if (want != e_info_scroll)
 {
  e_info_scroll = want;
  e_info_redraw(box);
 }
 return(1);
}

/**
 * e_opt_box_wait_key - Hold an information box until the user presses a key.
 * @box: the open box; @ask: the question the box asks, whose answer is the
 * key that takes it away.
 *
 * The About box and the System Info box stay until a key.  A resize is not
 * that key: the owner has already laid the desk and the box out again at the
 * new size.  While the box waits, what arrives from the loop waits for it.
 * The key is read as a question's answer, so one typed before the box was
 * shown does not take the box away before the user has read it.
 * Return: the key, or WPE_ESC when the owner could not draw the box again.
 */
static int e_opt_box_wait_key(WpeBox *box, WpeAsk *ask)
{
 int c;

#if  MOUSE
 e_hold_until_release("a click that opened an information box");
#endif
 while ((c = wpe_paint_ask_key(ask)) == WPE_RESIZE || e_info_scrolled(box, c))
 {
  if (box->pic == NULL)
   return(WPE_ESC);
  e_info_rebound(box);                 /* a box made larger needs less scroll, or none */
 }
#if  MOUSE
 e_hold_until_release("a click while an information box shows");
#endif
 return(c);
}

/**
 * e_opt_box_show - Show an information box until a key, then take it away.
 * @box: the box, with its rule and its draw hook; it is opened here.
 * @f: the current window.
 * Return: 0, or WPE_ESC when there was no memory for the box.
 */
static int e_opt_box_show(WpeBox *box, FENSTER *f)
{
 WpeAsk ask = WPE_ASK(box->what);

 fk_cursor(0);
 e_info_scroll = 0;
 e_info_total = 0;
 if (wpe_box_open(box) != WPE_BOX_DRAWN)
 {
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  return(WPE_ESC);
 }
 wpe_test_ctx_enter(WPE_TEST_CTX_MESSAGE, NULL);
 e_opt_box_wait_key(box, &ask);
 wpe_test_ctx_leave();
 if (box->pic != NULL)
  e_close_view(box->pic, 1);
 box->pic = NULL;
 wpe_box_close(box);
 return(0);
}

/**
 * e_opt_info_box_init - Set up an information box centred on the screen.
 * @box: receives the box; @what: its name for the trace; @draw: its draw
 * hook; @w: @h: its size, frame included; @f: the current window.
 */
static void e_opt_info_box_init(WpeBox *box, const char *what, WpeBoxDraw draw,
                                int w, int h, FENSTER *f)
{
 memset(box, 0, sizeof *box);
 box->what = what;
 box->draw = draw;
 box->self = f;
 box->place.anchor = WPE_BOX_CENTRED_SCREEN;
 box->place.w = w;
 box->place.h = h;
}

/**
 * e_about_box_draw - Draw the About box: the program, its version, who
 * wrote and keeps it, and its licence.
 * @box: the box, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_about_box_draw(WpeBox *box)
{
 FENSTER *f = box->self;
 char tmp[60];

 e_info_total = 0;                    /* counted again at every size */
 if (wpe_box_frame(box, NULL, f->fb->nr.fb, f->fb->nt.fb, f->fb->ne.fb) != 0)
  return(WPE_BOX_NO_MEMORY);

 WPE_FMT_SHOWN(tmp, "Version %s", VERSION);
#ifdef UNIX
 if (WpeIsXwin() && WpeIsProg())
  e_info_line(box, 9, 2, "XWindow Programming Environment", f->fb->et.fb);
 else if (WpeIsProg())
  e_info_line(box, 10, 2, "Window Programming Environment", f->fb->et.fb);
 else if (WpeIsXwin())
  e_info_line(box, 15, 2, "XWindow Editor", f->fb->et.fb);
 else
#endif
  e_info_line(box, 17, 2, "Window Editor", f->fb->et.fb);
 e_info_line(box, (E_ABOUT_CENTRE_W - (int)strlen(tmp)) / 2, 3, tmp, f->fb->et.fb);
 e_info_line(box, 2, 5, "Created by Fred Kruse, 1993", f->fb->nt.fb);
 e_info_line(box, 2, 6, "Continued by Dennis Payne, 2000-2006", f->fb->nt.fb);
 e_info_line(box, 2, 7, "Maintained by Juan Manuel Mendez Rey, 2026", f->fb->nt.fb);
 e_info_line(box, 2, 8, "https://codeberg.org/mendezr/xwpe", f->fb->nt.fb);
 e_info_line(box, 2, 10, "Copyright (C) 1993-2026", f->fb->nt.fb);
 e_info_line(box, 2, 11, "This software comes with ABSOLUTELY NO WARRANTY;", f->fb->nt.fb);
 e_info_line(box, 2, 12, "This is free software, and you are welcome to", f->fb->nt.fb);
 e_info_line(box, 2, 13, "redistribute it under certain conditions;", f->fb->nt.fb);
 e_info_line(box, 2, 14, "See 'Help\\Editor\\GNU Pub...' for details.", f->fb->nt.fb);
 return(WPE_BOX_DRAWN);
}

/*    About WE      */
int e_about_WE(FENSTER *f)
{
 WpeBox box;

 e_opt_info_box_init(&box, "the About box", e_about_box_draw,
                     E_ABOUT_W, E_ABOUT_H, f);
 return(e_opt_box_show(&box, f));
}

/*    delete everything    */
int e_clear_desk(FENSTER *f)
{
 int i;
 ECNT *cn = f->ed;
#if  MOUSE
 int g[4]; /*  = { 2, 0, 0, 0, };  */
   
 g[0] = 2;
#endif
 fk_cursor(0);
 for (i = cn->mxedt; i > 0; i--)
 {
  f = cn->f[cn->mxedt];
  if( e_window_close_by_user(f) == WPE_CLOSE_KEPT )
   return(WPE_ESC);
 }
 cn->mxedt = 0;
 e_window_stack_changed();       /* every window but the clipboard is gone */
#if  MOUSE
 fk_mouse(g);
#endif
 e_ini_desk(cn);
#if  MOUSE
 g[0] = 1;
 fk_mouse(g);
#endif
 return(0);
}

/*    redraw everything */
int e_repaint_desk(FENSTER *f)
{
 /* int j; */
 ECNT *cn = f->ed;
 int i, g[4];
#ifndef NO_XWINDOWS
 extern PIC *e_X_l_pic;
 PIC *sv_pic = NULL, *nw_pic = NULL;

 if (WpeIsXwin())
 {
  if (e_X_l_pic && e_X_l_pic != cn->f[cn->mxedt]->pic)
  {
   sv_pic = e_X_l_pic;
   nw_pic = e_open_view(e_X_l_pic->a.x, e_X_l_pic->a.y,
     e_X_l_pic->e.x, e_X_l_pic->e.y, 0, 2);
  }
  (*e_u_screen_reset)();
 }
#endif
 if (cn->mxedt < 1)
 {
  e_cls(f->fb->df.fb, f->fb->dc);
  e_ini_desk(f->ed);
#ifndef NO_XWINDOWS
  if ((WpeIsXwin()) && nw_pic)
  {
   e_close_view(nw_pic, 1);
   e_X_l_pic = sv_pic;
  }
#endif
  return(0);
 }
 cn->curedt = cn->mxedt;
 ini_repaint(cn);
 e_abs_refr();
 for (i = 1; i < cn->mxedt; i++)
 {
  e_firstl(cn->f[i], 0);
  e_schirm(cn->f[i], 0);
 }
 e_firstl(cn->f[i], 1);
 e_schirm(cn->f[i], 1);
#ifndef NO_XWINDOWS
 if (WpeIsXwin() && nw_pic)
 {
  e_close_view(nw_pic, 1);
  e_X_l_pic = sv_pic;
 }
#endif
#if  MOUSE
 g[0] = 2; fk_mouse(g);
#endif
 end_repaint();
 e_cursor(cn->f[i], 1);
#if  MOUSE
 g[0] = 0; fk_mouse(g);
 g[0] = 1; fk_mouse(g);
#endif
 return(0);
}

/*    write system information   */
/**
 * e_info_wrap - Print a string over as many lines as it needs, in a box.
 * @box: the open box; @dx: @dy: the first line's place from its corner;
 * @str: the string; @width: the most cells of a line; @col: colour.
 *
 * A path longer than the box is wide goes on the next row, as the System
 * Info box has always shown it; the rows the box has no room for are left
 * out (e_info_line cuts them at the frame).
 * Return: the rows the string takes (at least one).
 */
static int e_info_wrap(WpeBox *box, int dx, int dy, const char *str, int width,
                       int col)
{
 char buf[E_INFO_LINE_MAX];
 int len = strlen(str);
 int rows = 0;
 int pos = 0;

 if (width <= 0)
  return(0);
 while (pos < len)
 {
  int chunk = e_info_chunk_bytes(str + pos, width, E_INFO_LINE_MAX - 1);

  snprintf(buf, sizeof buf, "%.*s", chunk, str + pos);
  e_info_line(box, dx, dy + rows, buf, col);
  pos += chunk;
  rows++;
 }
 return(rows > 0 ? rows : 1);
}

/**
 * e_info_wrap_rows - How many rows e_info_wrap gives @str at @width cells.
 *
 * The same cut as the drawing's (e_info_chunk_bytes), so the box is as tall as
 * the rows it will hold, whatever the letters take: a wide letter two cells, a
 * byte that is no character four (\xe9).
 * Return: the rows, at least one.
 */
static int e_info_wrap_rows(const char *str, int width)
{
 int rows = 0, pos = 0, len = (int)strlen(str);

 while (pos < len)
 {
  pos += e_info_chunk_bytes(str + pos, width, E_INFO_LINE_MAX - 1);
  rows++;
 }
 return(rows > 0 ? rows : 1);
}

/**
 * e_sys_info_rows - How many rows the file and the directory take.
 * @f: the current window; @avail: the cells a value line holds.
 * @file_rows: @dir_rows: receive the counts.
 * @shown: receives the path the file line shows (@buf holds it when it is
 * the full path); @buf: @size: room for it.
 */
static void e_sys_info_rows(FENSTER *f, int avail, int *file_rows, int *dir_rows,
                            const char **shown, char *buf, size_t size)
{
 if (e_window_pane(f) != WPE_PANE_CLIPBOARD && strcmp(f->dirct, f->ed->dirct) != 0)
 {
  snprintf(buf, size, "%s%s%s", f->dirct, DIRS, f->datnam);
  *shown = buf;
 }
 else
 {
  if (wpe_path_copy(buf, size, e_window_title_text(f)) != 0)
   buf[0] = '\0';
  *shown = buf;
 }
 if (avail < 1)
  avail = 1;
 *file_rows = e_info_wrap_rows(*shown, avail);
 *dir_rows = e_info_wrap_rows(f->ed->dirct, avail);
}

/**
 * e_sys_info_width - The width of the System Info box on this screen.
 *
 * Most of the screen, with E_SYS_INFO_SIDE columns left to either side.
 */
static int e_sys_info_width(void)
{
 int w = MAXSCOL - 2 * E_SYS_INFO_SIDE;

 return(w < E_SYS_INFO_MIN_W ? E_SYS_INFO_MIN_W : w);
}

/**
 * e_sys_info_refresh - Fit the System Info box to the screen and its text.
 * @box: the box; its size follows the width of the screen and the length of
 * the paths, so a resize lays out the lines again.
 */
static void e_sys_info_refresh(WpeBox *box)
{
 FENSTER *f = box->self;
 char tmp[E_INFO_LINE_MAX];
 const char *shown;
 int w = e_sys_info_width();
 int file_rows, dir_rows;

 e_sys_info_rows(f, w - 1 - E_SYS_INFO_VALUE_ROOM, &file_rows, &dir_rows,
                 &shown, tmp, sizeof tmp);
 box->place.w = w;
 box->place.h = E_SYS_INFO_FIXED_ROWS + file_rows + dir_rows;
}

static WpeBoxDrawn e_sys_info_box_draw(WpeBox *box);   /* (below) */

/**
 * e_sys_info - Display the System Information dialog.
 * @f: Current window (FENSTER).  Used to read the filename, directory,
 *     and editor state for display.
 *
 * Shows a modal dialog with:
 *   - Current File:      filename (or full path if in a different directory)
 *   - Current Directory: the editor's working directory
 *   - Number of Files:   count of open editor buffers
 *
 * The dialog adapts to the terminal: width uses most of the screen,
 * and height grows when long paths wrap to multiple lines.
 *
 * Return: 0 on success, WPE_ESC on memory error.
 */
int e_sys_info(FENSTER *f)
{
 WpeBox box;

 e_opt_info_box_init(&box, "the System Info box", e_sys_info_box_draw,
                     E_SYS_INFO_MIN_W, E_SYS_INFO_FIXED_ROWS + 2, f);
 box.refresh = e_sys_info_refresh;
 return(e_opt_box_show(&box, f));
}

/**
 * e_sys_info_box_draw - Draw the System Information box where the owner
 * placed it, for the screen as it is now.
 * @box: the box.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_sys_info_box_draw(WpeBox *box)
{
 FENSTER *f = box->self;
 char tmp[E_INFO_LINE_MAX];
 const char *filepath;
 int avail = box->at.bx_right - box->at.bx_left - E_SYS_INFO_VALUE_ROOM;
 int file_rows, dir_rows, row = 2;
 int col = f->fb->nt.fb;

 e_info_total = 0;                    /* counted again at every size */

 if (wpe_box_frame(box, " Information ", f->fb->nr.fb, f->fb->nt.fb,
                   f->fb->ne.fb) != 0)
  return(WPE_BOX_NO_MEMORY);
 e_sys_info_rows(f, avail, &file_rows, &dir_rows, &filepath, tmp, sizeof tmp);

 e_info_line(box, 3, row, " Current File: ", col);
 if (e_window_pane(f) != WPE_PANE_CLIPBOARD)
  row +=e_info_wrap(box, E_SYS_INFO_VALUE_COL, row, filepath, avail, col);
 else
  row++;
 row++;

 e_info_line(box, 3, row, " Current Directory: ", col);
 row += e_info_wrap(box, E_SYS_INFO_VALUE_COL, row, f->ed->dirct, avail, col);
 row++;

 e_info_line(box, 3, row, " Number of Files: ", col);
 e_info_line(box, E_SYS_INFO_VALUE_COL, row,
   WpeNumberToString(f->ed->mxedt, WpeNumberOfPlaces(f->ed->mxedt), tmp), col);
 return(WPE_BOX_DRAWN);
}

/*   color adjustments  */
int e_ad_colors(FENSTER *f)
{
 int n, xa = 48, ya = 2, num = 5;
 OPTK *opt = MALLOC(num * sizeof(OPTK));

 opt[0].t = "Editor Colors";     opt[0].x = 0;  opt[0].o = 'E';
 opt[1].t = "Desk Colors";       opt[1].x = 0;  opt[1].o = 'D';
 opt[2].t = "Option Colors";     opt[2].x = 0;  opt[2].o = 'O';
 opt[3].t = "Progr. Colors";     opt[3].x = 0;  opt[3].o = 'P';
 opt[4].t = "AI pane Colors";    opt[4].x = 0;  opt[4].o = 'A';

 n = e_opt_sec_box(xa, ya, num, opt, f, 1);

 FREE(opt);
 if (n < 0)
  return(WPE_ESC);

 return(e_ad_colors_md(f, n));
}

#define E_COLOR_FRAME_W 80
#define E_COLOR_FRAME_H 23
#define E_COLOR_LIST_RIGHT 13
#define E_COLOR_PICKER_LEFT 28
#define E_COLOR_PREVIEW_INSET 1

typedef struct
{
 FENSTER *f;
 int md;
 int sw;
 int bg;
 int num;
} E_COLOR_BOX;

/**
 * e_color_list_at - Find the option list in the current colour-editor frame.
 * @box: the editor, already placed by the layout owner; @xa: @ya: receive
 * the option-list corner.
 *
 * Every repaint uses the current placement, so the choices and their mouse
 * targets stay inside the editor after its centred frame moves on a resize.
 */
static void e_color_list_at(WpeBox *box, int *xa, int *ya)
{
 *xa = box->at.bx_right - E_COLOR_LIST_RIGHT;
 *ya = box->at.bx_top + 1;
}

/**
 * e_color_draw - Draw the colour editor, its choices and its live preview.
 * @box: the centred editor.
 *
 * The preview belongs to this box, not to fixed screen coordinates: when the
 * user resizes the editor, the example and all colour controls move together.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY if the frame cannot be saved.
 */
static WpeBoxDrawn e_color_draw(WpeBox *box)
{
 E_COLOR_BOX *s = box->self;
 COLOR *frb = &s->f->fb->er;
 int xa, ya;

 if (wpe_box_frame(box, "Adjust Colors", s->f->fb->er.fb,
                   s->f->fb->et.fb, s->f->fb->es.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 e_color_list_at(box, &xa, &ya);
 e_pr_dif_colors(s->sw, xa, ya, s->f, 1, s->md);
 e_pr_col_kasten(xa - E_COLOR_PICKER_LEFT, ya + 1,
                 frb[s->sw + s->bg].f, frb[s->sw + s->bg].b, s->f, 0);
 e_pr_ed_beispiel(box->at.bx_left + E_COLOR_PREVIEW_INSET,
                  box->at.bx_top + E_COLOR_PREVIEW_INSET,
                  s->f, s->sw, s->md);
 return WPE_BOX_DRAWN;
}

/**
 * e_color_mode - Select the colour table and number of choices for an editor.
 * @s: receives the table offset and choice count; @md: the editor section.
 */
static void e_color_mode(E_COLOR_BOX *s, int md)
{
 if (md == 1)
 {
  s->bg = 11;
  s->num = 5;
 }
 else if (md == 2)
 {
  s->bg = 16;
  s->num = 15;
 }
 else if (md == 3)
 {
  s->bg = 32;
  s->num = 5;
 }
 else if (md == COLOR_MODE_AI)
 {
  s->bg = COLOR_AI_FIRST_ENTRY;
  s->num = COLOR_AI_ENTRIES;
 }
 else
 {
  s->bg = 0;
  s->num = 11;
 }
}

/**
 * e_color_close - Restore the editor's current background and leave the stack.
 * @box: the editor, whose saved view may have been replaced by a resize.
 */
static void e_color_close(WpeBox *box)
{
 if (box->pic != NULL)
  e_close_view(box->pic, 1);
 box->pic = NULL;
 wpe_box_close(box);
}

/**
 * e_color_after_picker - Repaint the desk and redraw the editor where it is.
 * @box: the editor beneath a picker that has just closed.
 *
 * Reopening would centre the editor again and lose its place.  Redrawing in
 * place also gives its next saved view the desk that is actually underneath.
 * Return: the draw verdict, so the caller can report an allocation failure.
 */
static WpeBoxDrawn e_color_after_picker(WpeBox *box)
{
 E_COLOR_BOX *s = box->self;

 e_repaint_desk(s->f);
 return wpe_box_redraw(box);
}

/**
 * e_color_entry_of_code - Which entry of the colour list a key or a click picks.
 * @c: what the key reader or the mouse reader returned.
 *
 * What the user gets: Alt with a digit, or a click on a name, selects that
 * entry of the list.  A typed letter never does: the codes are keys or
 * clicks of the key space.
 * Return: the entry's place in the list from 0, or -1 when @c picks none.
 */
static int e_color_entry_of_code(int c)
{
 if (c >= Alt1 && c < Alt1 + WPE_COLOR_ENTRY_COUNT)
  return(c - Alt1);
 if (c >= WPE_COLOR_ENTRY_FIRST &&
     c < WPE_COLOR_ENTRY_FIRST + WPE_COLOR_ENTRY_COUNT)
  return(c - WPE_COLOR_ENTRY_FIRST);
 return(-1);
}

/**
 * e_color_cell_of_code - Which cell of the colour picker a click picks.
 * @c: what the key reader or the mouse reader returned.
 * @x, @y: receive the picker's column and row of the cell, as the picker
 * keeps them.
 *
 * What the user gets: a click on a colour picks it.  A typed letter never
 * does, whatever its number.
 * Return: 1 when @c is a click on a cell, 0 otherwise.
 */
static int e_color_cell_of_code(int c, int *x, int *y)
{
 int cell;

 if (c < WPE_COLOR_CELL_FIRST ||
     c >= WPE_COLOR_CELL_FIRST + WPE_COLOR_CELL_COUNT)
  return(0);
 cell = c - WPE_COLOR_CELL_FIRST;
 *x = cell / WPE_COLOR_CELLS_PER_ROW;
 *y = cell % WPE_COLOR_CELLS_PER_ROW;
 return(1);
}

/*   install/execute color adjustments */
static int e_dif_colors(WpeBox *box)
{
 E_COLOR_BOX *s = box->self;
 COLOR *frb = &s->f->fb->er;
 int c = 0, xa, ya, entry;

 while (c != WPE_ESC)
 {
  e_color_list_at(box, &xa, &ya);
  e_pr_dif_colors(s->sw, xa, ya, s->f, 1, s->md);
  e_pr_col_kasten(xa - E_COLOR_PICKER_LEFT, ya + 1,
                  frb[s->sw + s->bg].f, frb[s->sw + s->bg].b, s->f, 0);
  e_pr_ed_beispiel(box->at.bx_left + E_COLOR_PREVIEW_INSET,
                   box->at.bx_top + E_COLOR_PREVIEW_INSET,
                   s->f, s->sw, s->md);
#if  MOUSE
  if ((c = wpe_paint_modal_getch()) == -1)
   c = e_opt_cw_mouse(xa, ya, s->md);
#else
  c = wpe_paint_modal_getch();
#endif
  if (c == WPE_RESIZE)
   continue;
  entry = e_color_entry_of_code(c);
  if (box->open == WPE_BOX_GONE_OPEN)
   c = WPE_ESC;
  else if (entry >= 0)
  {
   s->sw = entry;
   if (s->sw >= s->num) s->sw = s->num - 1;
  }
  else if (c == POS1)
   s->sw = 0;
  else if (c == ENDE)
   s->sw = s->num-1;
  else if (c == CUP)
   s->sw = (s->sw == 0) ? s->num-1 : s->sw-1;
  else if (c == CDO)
   s->sw = (s->sw == s->num-1) ? 0 : s->sw+1;
  else if (c == WPE_CR || c == AltA || c == CLE)
  {
   e_pr_dif_colors(s->sw, xa, ya, s->f, 0, s->md);
   *(frb+s->sw+s->bg) = e_n_clr(e_frb_menue(s->sw, box, s->f, s->md));
   if (e_color_after_picker(box) != WPE_BOX_DRAWN)
   {
    e_error(e_msg[ERR_LOWMEM], 1, s->f->fb);
    c = WPE_ESC;
   }
  }
 }
 return(c);
}

/**
 * e_ad_colors_md - Let the user adjust one section of the editor's colours.
 * @f: the window whose colour table is edited; @md: the colour section.
 *
 * The layout owner centres the complete editor and redraws it after a resize;
 * a smaller screen clips it at the usable top-left, as the other large boxes
 * are clipped.  Return: the key that closed the editor.
 */
int e_ad_colors_md(FENSTER *f, int md)
{
 E_COLOR_BOX s;
 WpeBox box;
 int sw;

 memset(&s, 0, sizeof s);
 memset(&box, 0, sizeof box);
 s.f = f;
 s.md = md;
 e_color_mode(&s, md);
 box.what = "the colour editor";
 box.self = &s;
 box.draw = e_color_draw;
 box.place.anchor = WPE_BOX_CENTRED_SCREEN;
 box.place.w = E_COLOR_FRAME_W;
 box.place.h = E_COLOR_FRAME_H;
 if (wpe_box_open(&box) != WPE_BOX_DRAWN)
 {
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  return WPE_ESC;
 }
 sw = e_dif_colors(&box);
 e_color_close(&box);
 e_repaint_desk(f);
 return sw;
}

char *text[] = {  "Border", "Bord. Bt.", "Text", "Txt Mrk.1", "Txt Mrk.2",
		  "Scrollbar", "Help Hdr.", "Help Btt.", "Help Mrk.",
		  "Breakpnt.", "Stop Brk.",
		  "Border", "Bord. Bt.", "Text", "Txt Mrk.", "Backgrnd.",
		  "Border", "Bord. Bt.", "Text", "Text Sw.",
		  "Write",  "Wrt. Mrk.", "Data", "Data M.A", "Data M.P",
		  "Switch", "Swtch. S.", "Swtch. A.", "Button",
		  "Bttn. Sw.", "Bttn. Ak.",
		  "Text", "Res. Wrd.", "Constants", "Pre-Proc.", "Comments",
		  "User", "Machinery", "Attention", "Error"
	       };

/*   draw color box */
void e_pr_dif_colors(int sw, int xa, int ya, FENSTER *f, int sw2, int md)
{
 int i, rfrb, cfrb, xe = xa + 12, ye, bg;
 char *header;

 if (md == 1)
 {
  ye = ya + 6;
  bg = 11;
  header = "Desk";
 }
 else if (md == 2)
 {
  ye = ya + 16;
  bg = 16;
  header = "Options";
 }
 else if (md == 3)
 {
  ye = ya + 6;
  bg = 31;
  header = "C-Prog.";
 }
 else if (md == COLOR_MODE_AI)
 {
  ye = ya + COLOR_AI_ENTRIES + 1;
  bg = COLOR_AI_FIRST_NAME;
  header = "AI pane";
 }
 else
 {
  ye = ya + 12;
  bg = 0;
  header = "Editor";
 }
 rfrb = sw2 == 0 ? f->fb->nt.fb : f->fb->fs.fb;
 e_std_rahmen(xa, ya, xe, ye, header, 0, rfrb, 0);
 for (i = 0; i < ye-ya-1; i++)
 {
  cfrb = i == sw ? f->fb->fz.fb : f->fb->ft.fb;
  e_pr_str_wsd(xa+2, ya+1+i,  text[i+bg], cfrb, 0, 0, 0, xa+1, xe-1);
 }
}

/*    color menu  */
#define E_X_COLOR_PICKER_W 28
#define E_X_COLOR_PICKER_H 20
#define E_X_COLOR_PICKER_FROM_PARENT 43
#define E_X_COLOR_PICKER_TOP 1

typedef struct
{
 WpeBox *parent;
 FENSTER *f;
 int md;
 int sw;
 int x;
 int y;
} E_X_COLOR_PICKER;

/**
 * e_color_picker_refresh - Keep a graphical picker's requested corner on its parent.
 * @box: the picker; its state names the open colour editor underneath.
 *
 * The owner places the parent before this box on a resize.  Deriving the hint
 * again here makes the nested picker follow that parent instead of remaining
 * at a corner saved from the old screen.
 */
static void e_color_picker_refresh(WpeBox *box)
{
 E_X_COLOR_PICKER *s = box->self;

 box->place.x_hint = s->parent->at.bx_right - E_X_COLOR_PICKER_FROM_PARENT;
 box->place.y_hint = s->parent->at.bx_top + E_X_COLOR_PICKER_TOP;
}

/**
 * e_color_picker_paint - Paint the current palette selection and parent preview.
 * @box: the placed picker.
 *
 * Both drawing systems use the boxes' current rectangles, so the example in
 * the parent changes colour without jumping back to its original screen cell.
 */
static void e_color_picker_paint(WpeBox *box)
{
 E_X_COLOR_PICKER *s = box->self;

 e_pr_x_col_kasten(box->at.bx_left + 2, box->at.bx_top + 1,
                   s->x, s->y, s->f, 1);
 e_pr_ed_beispiel(s->parent->at.bx_left + E_COLOR_PREVIEW_INSET,
                  s->parent->at.bx_top + E_COLOR_PREVIEW_INSET,
                  s->f, s->sw, s->md);
}

/**
 * e_color_picker_draw - Draw a graphical picker over its colour editor.
 * @box: the picker placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_color_picker_draw(WpeBox *box)
{
 E_X_COLOR_PICKER *s = box->self;

 if (wpe_box_frame(box, "Colors", s->f->fb->fs.fb, s->f->fb->fs.fb,
                   s->f->fb->fs.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 e_color_picker_paint(box);
 return WPE_BOX_DRAWN;
}

/**
 * e_frb_x_menue - Choose a palette colour in the graphical colour editor.
 * @sw: the selected entry; @parent: the editor beneath the picker; @f: its
 * window; @md: the colour section.
 *
 * The picker survives a resize at its parent-relative corner and restores its
 * own background on return; the caller then redraws the parent in place.
 */
int e_frb_x_menue(int sw, struct WpeBox *parent, FENSTER *f, int md)
{
 COLOR *frb = &(f->fb->er);
 E_X_COLOR_PICKER s;
 WpeBox box;
 int c = 1, fsv;

 if (md == 1) sw += 11;
 else if (md == 2) sw += 16;
 else if (md == 3) sw += 32;
 else if (md == COLOR_MODE_AI) sw += COLOR_AI_FIRST_ENTRY;
 fsv = frb[sw].fb;
 memset(&s, 0, sizeof s);
 memset(&box, 0, sizeof box);
 s.parent = parent;
 s.f = f;
 s.md = md;
 s.sw = sw;
 s.y = frb[sw].b;
 s.x = frb[sw].f;
 box.what = "the colour picker";
 box.self = &s;
 box.refresh = e_color_picker_refresh;
 box.draw = e_color_picker_draw;
 box.place.anchor = WPE_BOX_HINTED;
 box.place.w = E_X_COLOR_PICKER_W;
 box.place.h = E_X_COLOR_PICKER_H;
 if (wpe_box_open(&box) != WPE_BOX_DRAWN)
 {
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  return fsv;
 }
 do
 {
  if (c == WPE_RESIZE)
  {
   c = 0;
   continue;
  }
  if (box.open == WPE_BOX_GONE_OPEN)
   c = WPE_ESC;
  else if (c == CRI && s.y < 7) s.y++;
  else if (c == CLE && s.y > 0) s.y--;
  else if (c == CUP && s.x > 0) s.x--;
  else if (c == CDO && s.x < 15) s.x++;
  else
   (void)e_color_cell_of_code(c, &s.x, &s.y);
  frb[sw] = e_s_clr(s.x, s.y);
  e_color_picker_paint(&box);
#if  MOUSE
  if ((c = wpe_paint_modal_getch()) == -1)
   c = e_opt_ck_mouse(box.at.bx_left + 2, box.at.bx_top + 1, md);
#else
  c = wpe_paint_modal_getch();
#endif
 } while (c != WPE_ESC && c != WPE_CR);
 if (c == WPE_ESC)
  frb[sw] = e_n_clr(fsv);
 e_color_close(&box);
 return(frb[sw].fb);
}

/*   draw color box  */
void e_pr_x_col_kasten(int xa, int ya, int x, int y, FENSTER *f, int sw)
{
 int i, j, rfrb, ffrb, xe = xa + 25, ye = ya + 18;

 rfrb = sw == 0 ? f->fb->nt.fb : f->fb->fs.fb;
 ffrb = rfrb % 16;
 if (sw == 0)
  e_std_rahmen(xa-2, ya-1, xe, ye, "Colors", 0, rfrb, 0);
/*     e_pr_str((xa+xe-8)/2, ya-1, "Colors", rfrb, 0, 1, 
                                        f->fb->ms.f+16*(rfrb/16), 0);
*/
 for (j = 0; j < 8; j++)
  for (i = 0; i < 16; i++)
  {
   e_pr_char(3*j+xa, i+ya+1, ' ', 16*j+i);
   e_pr_char(3*j+xa+1, i+ya+1, 'x', 16*j+i);
   e_pr_char(3*j+xa+2, i+ya+1, ' ', 16*j+i);
  }
 for (i = 0; i < 18; i++)
 {
  e_pr_char(xa-1, i+ya, ' ', rfrb);
  e_pr_char(xe-1, i+ya, ' ', rfrb);
 }
 for (j = 0; j < 25; j++)
 {
  e_pr_char(j+xa-1, ya, ' ', rfrb);
  e_pr_char(j+xa-1, ye-1, ' ', rfrb);
 }
#ifdef NEWSTYLE
 if (!WpeIsXwin())
 {
#endif
  for (i = 0; i < 3; i++)
  {
   e_pr_char(3*y+xa+i, x+ya, RE5, x>0 ? 16*y+ffrb : rfrb );
   e_pr_char(3*y+xa+i, x+ya+2, RE5, x<15 ? 16*y+ffrb : rfrb );
  }
  e_pr_char(3*y+xa-1, x+ya+1, RE6, y<1 ? rfrb  : 16*(y-1)+ffrb);
  e_pr_char(3*y+xa+3, x+ya+1, RE6, y>6 ? rfrb  : 16*(y+1)+ffrb);
  e_pr_char(3*y+xa-1, x+ya, RE1, (y<1 || x<1) ? rfrb  : 16*(y-1)+ffrb);
  e_pr_char(3*y+xa+3, x+ya, RE2, (y>6 || x<1) ? rfrb  : 16*(y+1)+ffrb);
  e_pr_char(3*y+xa-1, x+ya+2, RE3, (y<1 || x>14) ? rfrb  : 16*(y-1)+ffrb);
  e_pr_char(3*y+xa+3, x+ya+2, RE4, (y>6 || x>14) ? rfrb  : 16*(y+1)+ffrb);
#ifdef NEWSTYLE
 }
 else e_make_xrect(3*y+xa, x+ya+1, 3*y+xa+2, x+ya+1, 1);
#endif
}

/*    draw color example   */
void e_pr_ed_beispiel(int xa, int ya, FENSTER *f, int sw, int md)
{
 COLOR *frb = &(f->fb->er);
 FARBE *fb = f->fb;
 int i, j, xe = xa+31, ye = ya+19;

 frb[sw] = e_s_clr(frb[sw].f, frb[sw].b);
 if (md == 1)
 {
  e_blk(xe-xa+1, xa+1, ya, fb->mt.fb);
  e_pr_str_wsd(xa+5, ya,  "Edit", fb->mt.fb, 0, 1, f->fb->ms.fb,
    xa+3, xa+11);
  e_pr_str_wsd(xa+18, ya,  "Options", fb->mz.fb, 0, 0, f->fb->ms.fb,
    xa+16, xa+27);
  for (i = ya+1; i < ye; i++)
   for (j = xa+1; j <= xe+1; j++)
   {
    e_pr_char(j, i, fb->dc, fb->df.fb);
    e_pr_char(j, i, fb->dc, fb->df.fb);
   }
  e_std_rahmen(xa+17, ya+1, xa+26, ya+3, NULL, 0, fb->mr.fb, 0);
  e_pr_str(xa+19, ya+2, "Colors", fb->mt.fb, 0, 1, fb->ms.fb, 0);
  e_blk(xe-xa+1, xa+1, ye, fb->mt.fb);
  e_pr_str_wsd(xa+4, ye, "Alt-F3 Close Window",
    fb->mt.fb, 0, 6, fb->ms.fb, xa+2, xa+25);
 }
 else if (md == 2)
 {
  e_std_rahmen(xa, ya, xe, ye, "Message", 1, fb->nr.fb, f->fb->ne.fb);
  for(i = ya+1; i < ye; i++) e_blk(xe-xa-1, xa+1, i, fb->nt.fb)
   ;
  e_pr_str(xa+4, ya+2, "Name:", f->fb->nt.fb, 0, 1,
    f->fb->nsnt.fb, f->fb->nt.fb);
  e_pr_str(xa+5, ya+3, "Active Write-Line ", fb->fa.fb, 0, 0, 0, 0);
  e_pr_str(xa+4, ya+5, "Name:", f->fb->nt.fb, 0, 1,
    f->fb->nsnt.fb, f->fb->nt.fb);
  e_pr_str(xa+5, ya+6, "Passive Write-Line", fb->fr.fb, 0, 0, 0, 0);
  e_pr_str(xa+4, ya+8, "Data:", f->fb->nt.fb, 0, 1,
    f->fb->nsnt.fb, f->fb->nt.fb);
  e_pr_str(xa+5, ya+9, "Active Marked ", f->fb->fz.fb, 0, 0, 0, 0);
  e_pr_str(xa+5, ya+10, "Passive Marked", f->fb->frft.fb, 0, 0, 0, 0);
  e_pr_str(xa+5, ya+11, "Data Text     ", f->fb->ft.fb, 0, 0, 0, 0);
  e_pr_str(xa+4, ya+13, "Switches:", f->fb->nt.fb, 0, 1,
    f->fb->nsnt.fb, f->fb->nt.fb);
  e_pr_str(xa+5, ya+14, "[X] Active Switch ", f->fb->fsm.fb, 0, 0, 0, 0);
  e_pr_str(xa+5, ya+15, "[ ] Passive Switch", f->fb->fs.fb, 4, 1,
    f->fb->nsft.fb, f->fb->fs.fb);
  e_pr_str(xa+6 , ye-2, "Button", f->fb->nz.fb, 0, -1,
    f->fb->ns.fb, f->fb->nt.fb);
  e_pr_str(xe-12 , ye-2, "Active", f->fb->nm.fb, 0, -1,
    f->fb->nm.fb, f->fb->nt.fb);
#ifdef NEWSTYLE
  if (WpeIsXwin())
  {
   e_make_xrect(xa+4, ya+3, xa+23, ya+3, 1);
   e_make_xrect(xa+4, ya+6, xa+23, ya+6, 1);
   e_make_xrect(xa+4, ya+9, xa+19, ya+11, 1);
   e_make_xrect_abs(xa+4, ya+9, xa+19, ya+9, 0);
   e_make_xrect(xa+4, ya+14, xa+23, ya+15, 1);
   e_make_xrect_abs(xa+4, ya+14, xa+23, ya+14, 0);
  }
#endif
 }
 else
 {
  e_std_rahmen(xa, ya, xe, ye, "Filename", 1, fb->er.fb, fb->es.fb);
  e_mouse_bar(xe, ya+1, ye-ya-1, 0, fb->em.fb);
  e_mouse_bar(xa+20, ye, 11, 1, fb->em.fb);
  e_pr_char(xe-3, ya, WZN, fb->es.fb);
#ifdef NEWSTYLE
  if (!WpeIsXwin())
  {
#endif
   e_pr_char(xe-4, ya, '[', fb->er.fb);
   e_pr_char(xe-2, ya, ']', fb->er.fb);
#ifdef NEWSTYLE
  }
  else e_make_xrect(xe-4, ya, xe-2, ya, 0);
#endif
  for (i = ya+1; i < ye; i++) e_blk(xe-xa-1, xa+1, i, fb->et.fb);
  if (md == 3)
  {
   e_pr_str(xa+4, ya+3, "#Preprozessor Comands", fb->cp.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+5, "This are C-Text Colors", fb->ct.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+7, "int char {} [] ; ,", fb->cr.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+9, "\"Constants\" 12 0x13", fb->ck.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+11, "/*   Comments    */", fb->cc.fb, 0, 0, 0, 0);
  }
  else if (md == COLOR_MODE_AI)
  {
   /* One line per role, at the rows e_opt_bs_mouse_ai maps clicks on. */
   e_pr_str(xa+4, ya+OPT_AI_EXAMPLE_USER_LINE, "You: what does this do?",
     fb->aiu.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+OPT_AI_EXAMPLE_REPLY_LINE, "AI: it returns the sum",
     fb->et.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+OPT_AI_EXAMPLE_MACHINERY_LINE, "[agent] running the tests",
     fb->aim.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+OPT_AI_EXAMPLE_ATTENTION_LINE, ">> y = allow   n / Esc = deny",
     fb->aia.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+OPT_AI_EXAMPLE_ERROR_LINE, "[AI edit] backend error",
     fb->aie.fb, 0, 0, 0, 0);
  }
  else
  {
   e_pr_str(xa+4, ya+3, "This are the Editor Colors", fb->et.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+4, "And this is a marked Line", fb->ez.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+5, "This is a found word", fb->et.fb, 0, 0, 0, 0);
   e_pr_str(xa+14, ya+5, "found", fb->ek.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+8, "Help Header", fb->hh.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+9, "This is a marked Word", fb->et.fb, 0, 0, 0, 0);
   e_pr_str(xa+14, ya+9, "marked", fb->hm.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+10, "in the Help File", fb->et.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+11, "Help Button", fb->hb.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+14, "This is a Breakpoint", fb->db.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+15, "Stop at Breakpoint", fb->dy.fb, 0, 0, 0, 0);
   e_pr_str(xa+4, ya+OPT_UNCONFIRMED_BRK_LINE,
     "An unconfirmed Breakpoint", fb->du.fb, 0, 0, 0, 0);
  }
 }
 frb[sw] = e_s_clr(frb[sw].f, frb[sw].b);
}

/*   Save - Options - Menu   */
/* What Save Options asks when the option file's path is longer than its field. */
#define E_OPT_SAVE_LONG_FMT "Save the options to\n%s\n?"

/**
 * e_opt_save_to_long_path - Save Options when the field cannot hold the path.
 * @f: the window.
 *
 * The name field holds E_ARG_FIELD_MAX bytes; a deeper option file (a
 * project folder far down the tree) would be cut there, and Enter would
 * then save to a file the user never named.  Instead the whole path is
 * shown, read-only, and Yes saves there.
 * Return: as e_opt_save.
 */
static int e_opt_save_to_long_path(FENSTER *f)
{
 size_t size = strlen(E_OPT_SAVE_LONG_FMT) + strlen(f->ed->optfile) + 1;
 char *ask = MALLOC(size);
 int answer;

 if (!ask)
  return(0);
 snprintf(ask, size, E_OPT_SAVE_LONG_FMT, f->ed->optfile);
 answer = e_message(1, ask, f);
 FREE(ask);
 if (answer != 'Y')
  return(0);
 e_save_opt(f);
 return(1);
}

int e_opt_save(FENSTER *f)
{
 int ret;
 char tmp[E_ARG_FIELD_MAX + 1];

 if (e_opt_say_file_missing(f->ed, E_OPT_NOT_SAVED))
  return(0);

 if (strlen(f->ed->optfile) > E_ARG_FIELD_MAX)
  return(e_opt_save_to_long_path(f));
 snprintf(tmp, sizeof tmp, "%s", f->ed->optfile);
 ret = e_add_arguments(tmp, sizeof tmp, "Save Option File", f, 0, AltS, NULL);
 if (ret)
 {
  f->ed->optfile = REALLOC(f->ed->optfile, (strlen(tmp)+1)*sizeof(char));
  strcpy(f->ed->optfile, tmp);
  e_save_opt(f);
 }
 return(ret);
}

/* ---- The key style: one place decides what each style brings ---- */

/** The option bits the Modern keys bring with them: the style bit, and the
    three that make a block a selection that typing replaces, that take back
    an auto-indent nobody used and that keep the file's last line break. */
#define E_KEYS_MODERN_BITS \
 (ED_CUA_STYLE | ED_BLOCK_SELECTION | ED_TRIM_AUTO_INDENT | ED_KEEP_FILE_ENDING)

#define E_KEYS_NOTICE_FMT \
 "Keys are now Modern: %s debugs, %s runs. Change: Options > Editor > Keys"
#define E_KEYS_NOTICE_LEN 160
#define E_KEYS_NAME_LEN 32

static int e_keys_session_style = E_KEYS_STYLE_NONE;  /* --keys / XWPE_KEYS for this run */
static int e_keys_file_edopt = 0;      /* the options as the file gave them, while a session style overrides */
static int e_keys_notice_seen = 0;     /* the file says KeysNotice : 1 */
static int e_keys_notice_pending = 0;  /* the file was migrated at this start */

/**
 * e_keys_style_from_text - The key style a word names.
 * @text: "borland" or "modern", in any case.
 * Return: WPE_STYLE_BORLAND or WPE_STYLE_MODERN, E_KEYS_STYLE_NONE for any
 * other word.  The one parser of --keys and XWPE_KEYS.
 */
int e_keys_style_from_text(const char *text)
{
 if (text && WpeStrccmp(E_KEYS_TEXT_BORLAND, (char *)text) == 0)
  return(WPE_STYLE_BORLAND);
 if (text && WpeStrccmp(E_KEYS_TEXT_MODERN, (char *)text) == 0)
  return(WPE_STYLE_MODERN);
 return(E_KEYS_STYLE_NONE);
}

/**
 * e_keys_arg_takes_value - Is @arg the form of --keys whose style is the
 * next argument?
 *
 * The argument loops of main skip the word that follows it, so a style name
 * is never opened as a file.
 */
int e_keys_arg_takes_value(const char *arg)
{
 return(arg && strcmp(arg, E_KEYS_OPTION) == 0);
}

/**
 * e_keys_session_read - Take the key style a run is asked for.
 * @argc, @argv: the command line; @bad: out, the word that is no style.
 *
 * "--keys borland|modern" (or "--keys=...") wins over $XWPE_KEYS, which wins
 * over the option file.  The style is for this run only: it is never written
 * to xwperc (e_keys_edopt_for_file), so a README line like "xwpe --keys
 * modern file.c" cannot change a user's file.  Setting either also means the
 * first-run question is not asked.
 * Return: 0, or -1 with *@bad set when the word names no style.
 */
int e_keys_session_read(int argc, char **argv, const char **bad)
{
 const char *env = getenv(E_KEYS_ENV);
 const char *word = NULL;
 size_t len = strlen(E_KEYS_OPTION);
 int i, style;

 e_keys_session_style = E_KEYS_STYLE_NONE;
 if (env && env[0])
  word = env;
 for (i = 1; i < argc; i++)
 {
  if (e_keys_arg_takes_value(argv[i]) && i + 1 < argc)
   word = argv[i + 1];
  else if (strncmp(argv[i], E_KEYS_OPTION "=", len + 1) == 0)
   word = argv[i] + len + 1;
  else if (e_keys_arg_takes_value(argv[i]))
   word = "";
 }
 if (!word)
  return(0);
 style = e_keys_style_from_text(word);
 if (style == E_KEYS_STYLE_NONE)
 {
  *bad = word;
  return(-1);
 }
 e_keys_session_style = style;
 return(0);
}

/** e_keys_session_wanted - Was this run given a key style (so no question is asked)? */
int e_keys_session_wanted(void)
{
 return(e_keys_session_style != E_KEYS_STYLE_NONE);
}

/**
 * e_keys_session_apply - Put the style this run was asked for over the file's.
 * @cn: the editor, its options read.
 *
 * Modern brings its option bits with it (the selection that typing replaces,
 * the trimmed auto-indent, the kept last line break); Borland takes only the
 * style bit away, so a profile that also chose a block mode keeps it.  The
 * file's own bits are kept for e_keys_edopt_for_file.
 */
void e_keys_session_apply(ECNT *cn)
{
 if (e_keys_session_style == E_KEYS_STYLE_NONE)
  return;
 e_keys_file_edopt = cn->edopt;
 if (e_keys_session_style == WPE_STYLE_MODERN)
  cn->edopt |= E_KEYS_MODERN_BITS;
 else
  cn->edopt &= ~ED_CUA_STYLE;
}

/**
 * e_keys_edopt_for_file - The editor options to write to xwperc.
 * @cn: the editor.
 *
 * While a session style overrides the file, the file keeps the style bits it
 * had: only what the user sets in Options > Editor > Keys is written.
 */
int e_keys_edopt_for_file(const ECNT *cn)
{
 if (e_keys_session_style == E_KEYS_STYLE_NONE)
  return(cn->edopt);
 return((cn->edopt & ~E_KEYS_MODERN_BITS) | (e_keys_file_edopt & E_KEYS_MODERN_BITS));
}

/** e_keys_session_release - The user chose keys in the dialog: the session style ends. */
static void e_keys_session_release(void)
{
 e_keys_session_style = E_KEYS_STYLE_NONE;
}

/**
 * e_keys_preset - The option bits a key style sets together.
 * @edopt: the options now; @modern: 1 for Modern, 0 for Borland.
 *
 * What the first-run question, the one-time upgrade of an old CUA profile and
 * the Keys radio of the dialog all apply: Modern is the style bit plus the
 * selection, trim and kept-ending bits; Borland clears those four, and keeps
 * a WordStar block mode a user chose.
 * Return: the new options.
 */
int e_keys_preset(int edopt, int modern)
{
 if (modern)
  return(edopt | E_KEYS_MODERN_BITS);
 return(edopt & ~E_KEYS_MODERN_BITS);
}

/**
 * e_keys_migrate - Take an options file from the CUA key style to Modern, once.
 * @cn: the editor, its own options file just read.
 *
 * The style the 1.6 versions called CUA is now Modern.  A file that has its
 * bit and none of the bits Modern added, and does not yet say it was
 * upgraded, gets those bits set: without them the user would have Modern keys
 * with the old block marks, no replace-on-type and no trim.  Only the user's
 * own file is upgraded (a project's xwperc is not rewritten), and not on a
 * run that was given a style: the upgrade waits for a normal start.
 */
void e_keys_migrate(ECNT *cn)
{
 int added = ED_BLOCK_SELECTION | ED_TRIM_AUTO_INDENT | ED_KEEP_FILE_ENDING;

 if (e_keys_session_style != E_KEYS_STYLE_NONE || e_keys_notice_seen)
  return;
 if (e_opt_user_file || e_opt_file_missing(cn))
  return;
 if (!(cn->edopt & ED_CUA_STYLE) || (cn->edopt & added))
  return;
 cn->edopt = e_keys_preset(cn->edopt, 1);
 e_keys_notice_pending = 1;
}

/** e_keys_notice_wanted - Was the file upgraded at this start, and not yet said so? */
int e_keys_notice_wanted(void)
{
 return(e_keys_notice_pending);
}

/**
 * e_keys_notice_shown - Say once that the keys changed, and record that it was said.
 * @cn: the editor, its first window open.
 *
 * The status row names the two keys whose meaning moved furthest (F5 and
 * Ctrl-F5 both start the program); the file gets KeysNotice : 1 by the same
 * save, so the notice and the upgrade never come back.
 */
void e_keys_notice_shown(ECNT *cn)
{
 char line[E_KEYS_NOTICE_LEN];
 char debug_key[E_KEYS_NAME_LEN];
 WpeRowKey keys[2] = { { NULL, 0, 0 }, { NULL, 0, 0 } };
 const char *name;

 if (!e_keys_notice_pending)
  return;
 e_keys_notice_pending = 0;
 e_keys_notice_seen = 1;
 if (cn->mxedt >= 0 && cn->f[0])
  e_opt_save_unasked(cn->f[0]);
 if (!cn->fb)
  return;
 name = wpe_binding_key_name(WPE_ACT_DEBUG_RUN, WPE_STYLE_MODERN);
 snprintf(debug_key, sizeof debug_key, "%s", name ? name : "Debug");
 name = wpe_binding_key_name(WPE_ACT_RUN, WPE_STYLE_MODERN);
 snprintf(line, sizeof line, E_KEYS_NOTICE_FMT, debug_key, name ? name : "Run");
 keys[0].words = debug_key;
 keys[0].key = wpe_binding_key_code(WPE_ACT_DEBUG_RUN, WPE_STYLE_MODERN);
 keys[1].words = name;
 keys[1].key = wpe_binding_key_code(WPE_ACT_RUN, WPE_STYLE_MODERN);
 e_row_keys(line, keys, E_ROW_KEYS_N(keys));
 e_status_say_at_start(cn->f[0], line);
}

/* ---- The first-run question: which keys does a new profile want? ---- */

#define E_KEYS_ASK_NAME "Keys"
#define E_KEYS_ASK_LINES 6
/* Said so that a user who picks Modern does not take the Borland bar for the
   wrong choice. */
#define E_KEYS_ASK_MENUS_LINE "The menus are the same in both; the keys beside the items change"
#define E_KEYS_ASK_MODERN_FMT "Modern: %s saves, %s undoes, %s debugs, as in VS Code"
#define E_KEYS_ASK_BORLAND_FMT "Borland: %s saves, %s builds, as in Turbo C"
#define E_KEYS_ASK_LINE_MAX 96
#define E_KEYS_ASK_MARGIN 6          /* the frame and the room around the text */
#define E_KEYS_ASK_BUTTON_ROW_UP 2   /* rows from the box's bottom to its buttons */
#define E_KEYS_ASK_BOX_BOTTOM 6      /* rows the box keeps clear below it */
#define E_KEYS_ASK_BOX_PAD 5         /* rows the frame and blanks take besides the text */
#define E_KEYS_ASK_MODERN_X 4
#define E_KEYS_ASK_BORLAND_X 24
#define E_KEYS_ASK_CANCEL_BACK 9     /* columns from the right edge to Cancel */
#define E_KEYS_CHOSEN_FMT "Keys: %s. Options > Editor > Keys changes it"
#define E_KEYS_CHOSEN_MODERN_FMT \
 "Keys: Modern. %s: commands and files. Options > Editor > Keys changes it"

/**
 * e_keys_ask_allowed - May the first-run question be put now?
 *
 * Not when the run was given a style (--keys, XWPE_KEYS), and on the terminal
 * path not when the input or the screen is not a terminal: a pipe or a
 * script, and "git commit" with this editor as $EDITOR on a terminal that has
 * been redirected, never meet a box with nobody to answer it.  X11 and
 * Wayland show the box as a dialog.
 */
int e_keys_ask_allowed(void)
{
 if (e_keys_session_wanted())
  return(0);
 if (WpeIsXwin())
  return(1);
 return(isatty(0) && isatty(1));
}

/**
 * e_keys_ask_box - Put the question and read the answer.
 * @f: a window of the editor.
 * Return: WPE_STYLE_MODERN or WPE_STYLE_BORLAND; Esc is Borland, the style the
 * editor started in, and the question is not asked again (the configuration
 * folder exists from now on).
 *
 * Enter takes the focused button, which is Modern: the choice a user who
 * presses Enter without reading gets is the style most people already know.
 * The keys the two lines name come from the key table, so the box cannot
 * promise a key the style does not have.
 */
static int e_keys_ask_box(FENSTER *f)
{
 W_OPTSTR *o = e_init_opt_kst(f);
 char text[E_KEYS_ASK_LINES][E_KEYS_ASK_LINE_MAX];
 char a[E_KEYS_NAME_LEN], b[E_KEYS_NAME_LEN], c[E_KEYS_NAME_LEN];
 int i, ret, mxlen = 0, len;

 if (!o)
  return(E_KEYS_STYLE_NONE);
 snprintf(a, sizeof a, "%s", wpe_binding_key_name(WPE_ACT_SAVE, WPE_STYLE_MODERN));
 snprintf(b, sizeof b, "%s", wpe_binding_key_name(WPE_ACT_EDIT_UNDO, WPE_STYLE_MODERN));
 snprintf(c, sizeof c, "%s", wpe_binding_key_name(WPE_ACT_DEBUG_RUN, WPE_STYLE_MODERN));
 snprintf(text[0], sizeof text[0], "%s", "Which keys do you want?");
 text[1][0] = '\0';
 snprintf(text[2], sizeof text[2], E_KEYS_ASK_MODERN_FMT, a, b, c);
 snprintf(a, sizeof a, "%s", wpe_binding_key_name(WPE_ACT_SAVE, WPE_STYLE_BORLAND));
 snprintf(b, sizeof b, "%s", wpe_binding_key_name(WPE_ACT_MAKE, WPE_STYLE_BORLAND));
 snprintf(text[3], sizeof text[3], E_KEYS_ASK_BORLAND_FMT, a, b);
 snprintf(text[4], sizeof text[4], "%s", E_KEYS_ASK_MENUS_LINE);
 snprintf(text[5], sizeof text[5], "%s", "Options > Editor > Keys changes it later");
 for (i = 0; i < E_KEYS_ASK_LINES; i++)
 {
  len = (int)strlen(text[i]);
  if (len > mxlen)
   mxlen = len;
 }
 o->ye = MAXSLNS - E_KEYS_ASK_BOX_BOTTOM;
 o->ya = o->ye - E_KEYS_ASK_LINES - E_KEYS_ASK_BOX_PAD;
 o->xa = (MAXSCOL - mxlen - E_KEYS_ASK_MARGIN) / 2;
 o->xe = o->xa + mxlen + E_KEYS_ASK_MARGIN;
 o->bgsw = 0;
 o->name = E_KEYS_ASK_NAME;
 for (i = 0; i < E_KEYS_ASK_LINES; i++)
  e_add_txtstr((o->xe - o->xa - (int)strlen(text[i])) / 2, 2 + i, text[i], o);
 o->crsw = AltM;
 o->guarded = !wpe_paint_opens_in_key_turn();   /* it opens by itself at the first start */
 o->guard_row = 2 + 1;                          /* the blank line under the question */
 e_add_bttstr(E_KEYS_ASK_MODERN_X, o->ye - o->ya - E_KEYS_ASK_BUTTON_ROW_UP, 0, AltM, "Modern", NULL, o);
 e_add_bttstr(E_KEYS_ASK_BORLAND_X, o->ye - o->ya - E_KEYS_ASK_BUTTON_ROW_UP, 0, AltB, "Borland", NULL, o);
 e_add_bttstr(o->xe - o->xa - E_KEYS_ASK_CANCEL_BACK, o->ye - o->ya - E_KEYS_ASK_BUTTON_ROW_UP, -1,
              WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst_message(o);
 freeostr(o);
 if (ret == AltM)
  return(WPE_STYLE_MODERN);
 return(WPE_STYLE_BORLAND);   /* Borland, or Esc: the editor makes its folder at every start, so it cannot ask twice */
}

/**
 * e_keys_chosen_line - The status row's words after the first-run choice.
 * @line, @n: the destination; @style: the style chosen.
 *
 * It names the style, says where to change it and, for the Modern keys, the
 * key that lists every command and file, from the key table, so a user who
 * does not know the keys finds the palette first.
 */
static void e_keys_chosen_line(char *line, size_t n, int style)
{
 const char *key = wpe_binding_key_name(WPE_ACT_QUICK_OPEN, WPE_STYLE_MODERN);

 if (style == WPE_STYLE_MODERN && key != NULL)
  wpe_fmt_shown(line, n, E_KEYS_CHOSEN_MODERN_FMT, key);
 else
  wpe_fmt_shown(line, n, E_KEYS_CHOSEN_FMT, style == WPE_STYLE_MODERN ? "Modern" : "Borland");
}

/**
 * e_keys_first_run - Ask a new profile which keys it wants, and keep the answer.
 * @cn: the editor, its desk drawn.
 *
 * The answer is written to the user's option file at once, so the question is
 * asked once; the status row says which keys are in force and where to change
 * them.  Esc keeps the Borland keys.
 */
void e_keys_first_run(ECNT *cn)
{
 char line[E_KEYS_NOTICE_LEN];
 int style = e_keys_ask_box(cn->f[0]);

 cn->edopt = e_keys_preset(cn->edopt, style == WPE_STYLE_MODERN);
 e_switch_blst(cn);
 e_opt_save_unasked(cn->f[0]);
 e_keys_chosen_line(line, sizeof line, style);
 e_status_say_at_start(cn->f[0], line);
}

int WpeReadGeneral(ECNT *cn, char *section, char *option, char *value)
{
 if (WpeStrccmp("Data", option) == 0)
  e_eol_set_default(cn, atoi(value));
 else if (WpeStrccmp("Autosave", option) == 0)
  cn->autosv = atoi(value);
 else if (WpeStrccmp("MaxColumn", option) == 0)
  e_number_load(cn, WPE_NUM(WPE_NUM_MAXCOL), value);
 else if (WpeStrccmp("Tab", option) == 0)
  e_number_load(cn, WPE_NUM(WPE_NUM_TAB), value);
 else if (WpeStrccmp("MaxChanges", option) == 0)
  e_number_load(cn, WPE_NUM(WPE_NUM_MAXCHG), value);
 else if (WpeStrccmp("NumUndo", option) == 0)
  e_number_load(cn, WPE_NUM(WPE_NUM_NUMUNDO), value);
 else if (WpeStrccmp("Options1", option) == 0)
  cn->flopt = atoi(value);
 else if (WpeStrccmp("Options2", option) == 0)
  cn->edopt = e_opt_option_number(value);
 else if (WpeStrccmp("KeysNotice", option) == 0)
  e_keys_notice_seen = atoi(value) != 0;
 else if (WpeStrccmp("InfoDir", option) == 0)
 {
  WpeFree(info_file);
  info_file = WpeStrdup(value);
 }
 else if (WpeStrccmp("AutoIndent", option) == 0)
  e_number_load(cn, WPE_NUM(WPE_NUM_AUTOINDENT), value);
 else if (WpeStrccmp("PrintCmd", option) == 0)
 {
  WpeFree(cn->print_cmd);       /* the start's own command, or the one of a file read before */
  cn->print_cmd = WpeStrdup(value);
 }
 else if (WpeStrccmp("Version", option) == 0)
 {
  sscanf(value, "%d.%d.%d", &cn->major, &cn->minor, &cn->patch);
 }
 return 0;
}

int WpeWriteGeneral(ECNT *cn, char *section, FILE *opt_file)
{
 wpe_optline_section(&e_opt_w, section);
 e_opt_put_text(opt_file, "Version", VERSION);
 fprintf(opt_file, "Data : %d\n", e_eol_data_key(cn));
 fprintf(opt_file, "Autosave : %d\n", cn->autosv);
 e_number_write(cn, WPE_NUM(WPE_NUM_MAXCOL), opt_file);
 e_number_write(cn, WPE_NUM(WPE_NUM_TAB), opt_file);
 e_number_write(cn, WPE_NUM(WPE_NUM_MAXCHG), opt_file);
 e_number_write(cn, WPE_NUM(WPE_NUM_NUMUNDO), opt_file);
 fprintf(opt_file, "Options1 : %d\n", cn->flopt);
 fprintf(opt_file, "Options2 : %d\n", e_keys_edopt_for_file(cn));
 if (e_keys_notice_seen)
  fprintf(opt_file, "KeysNotice : 1\n");
 e_opt_put_text(opt_file, "InfoDir", info_file);
 e_number_write(cn, WPE_NUM(WPE_NUM_AUTOINDENT), opt_file);
 e_opt_put_text(opt_file, "PrintCmd", cn->print_cmd);
 return 0;
}

int WpeReadColor(ECNT *cn, char *section, char *option, char *value)
{
 FARBE *fb = NULL;
 COLOR *c = NULL;
 int convert = 0; /* Convert old X11 colors to new colors */

 if (WpeStrccmp("Term", section + strlen(OPT_SECTION_COLOR) + 1) == 0)
 {
  if (!u_fb)
  {
   u_fb = WpeMalloc(sizeof(FARBE));
   FARBE_Init(u_fb);
  }
  fb = u_fb;
 }
 if (WpeStrccmp("X11", section + strlen(OPT_SECTION_COLOR) + 1) == 0)
 {
  if (!x_fb)
  {
   x_fb = WpeMalloc(sizeof(FARBE));
   FARBE_Init(x_fb);
  }
  fb = x_fb;
  if ((cn->major <= 1) && (cn->minor <= 5) && (cn->patch <= 27))
   convert = 1;
 }
 if (WpeStrccmp("er", option) == 0)
  c = &fb->er;
 else if (WpeStrccmp("es", option) == 0)
  c = &fb->es;
 else if (WpeStrccmp("et", option) == 0)
  c = &fb->et;
 else if (WpeStrccmp("ez", option) == 0)
  c = &fb->ez;
 else if (WpeStrccmp("ek", option) == 0)
  c = &fb->ek;
 else if (WpeStrccmp("em", option) == 0)
  c = &fb->em;
 else if (WpeStrccmp("hh", option) == 0)
  c = &fb->hh;
 else if (WpeStrccmp("hb", option) == 0)
  c = &fb->hb;
 else if (WpeStrccmp("hm", option) == 0)
  c = &fb->hm;
 else if (WpeStrccmp("db", option) == 0)
  c = &fb->db;
 else if (WpeStrccmp("dy", option) == 0)
  c = &fb->dy;
 else if (WpeStrccmp("mr", option) == 0)
  c = &fb->mr;
 else if (WpeStrccmp("ms", option) == 0)
  c = &fb->ms;
 else if (WpeStrccmp("mt", option) == 0)
  c = &fb->mt;
 else if (WpeStrccmp("mz", option) == 0)
  c = &fb->mz;
 else if (WpeStrccmp("df", option) == 0)
  c = &fb->df;
 else if (WpeStrccmp("nr", option) == 0)
  c = &fb->nr;
 else if (WpeStrccmp("ne", option) == 0)
  c = &fb->ne;
 else if (WpeStrccmp("nt", option) == 0)
  c = &fb->nt;
 else if (WpeStrccmp("nsnt", option) == 0)
  c = &fb->nsnt;
 else if (WpeStrccmp("fr", option) == 0)
  c = &fb->fr;
 else if (WpeStrccmp("fa", option) == 0)
  c = &fb->fa;
 else if (WpeStrccmp("ft", option) == 0)
  c = &fb->ft;
 else if (WpeStrccmp("fz", option) == 0)
  c = &fb->fz;
 else if (WpeStrccmp("frft", option) == 0)
  c = &fb->frft;
 else if (WpeStrccmp("fs", option) == 0)
  c = &fb->fs;
 else if (WpeStrccmp("nsft", option) == 0)
  c = &fb->nsft;
 else if (WpeStrccmp("fsm", option) == 0)
  c = &fb->fsm;
 else if (WpeStrccmp("nz", option) == 0)
  c = &fb->nz;
 else if (WpeStrccmp("ns", option) == 0)
  c = &fb->ns;
 else if (WpeStrccmp("nm", option) == 0)
  c = &fb->nm;
 else if (WpeStrccmp("of", option) == 0)
  c = &fb->of;
 else if (WpeStrccmp("ct", option) == 0)
  c = &fb->ct;
 else if (WpeStrccmp("cr", option) == 0)
  c = &fb->cr;
 else if (WpeStrccmp("ck", option) == 0)
  c = &fb->ck;
 else if (WpeStrccmp("cp", option) == 0)
  c = &fb->cp;
 else if (WpeStrccmp("cc", option) == 0)
  c = &fb->cc;
 else if (WpeStrccmp("aiu", option) == 0)
  c = &fb->aiu;
 else if (WpeStrccmp("aim", option) == 0)
  c = &fb->aim;
 else if (WpeStrccmp("aia", option) == 0)
  c = &fb->aia;
 else if (WpeStrccmp("aie", option) == 0)
  c = &fb->aie;
 else if (WpeStrccmp("du", option) == 0)
  c = &fb->du;
 else if (WpeStrccmp("dc", option) == 0)
  fb->dc = atoi(value);
 else if (WpeStrccmp("ws", option) == 0)
  fb->ws = atoi(value);
 if (c != NULL)
 {
  sscanf(value, "%d%d", &c->f, &c->b);
  if (convert)
  {
   switch (c->f)
   {
    case 1: c->f = 4; break;
    case 3: c->f = 6; break;
    case 4: c->f = 1; break;
    case 6: c->f = 3; break;
    case 9: c->f = 12; break;
    case 11: c->f = 14; break;
    case 12: c->f = 9; break;
    case 14: c->f = 11; break;
    default: break;
   }
   switch (c->b)
   {
    case 1: c->b = 4; break;
    case 3: c->b = 6; break;
    case 4: c->b = 1; break;
    case 6: c->b = 3; break;
    case 9: c->b = 12; break;
    case 11: c->b = 14; break;
    case 12: c->b = 9; break;
    case 14: c->b = 11; break;
    default: break;
   }
  }
  *c = e_s_clr(c->f, c->b);
 }
 return 0;
}

int WpeWriteColor(ECNT *cn, char *section, FILE *opt_file)
{
 FARBE *fb;

 if (WpeStrccmp("Term", section + strlen(OPT_SECTION_COLOR) + 1) == 0)
  fb = u_fb;
 if (WpeStrccmp("X11", section + strlen(OPT_SECTION_COLOR) + 1) == 0)
  fb = x_fb;
 fprintf(opt_file, "er : %d %d\n", fb->er.f, fb->er.b);
 fprintf(opt_file, "es : %d %d\n", fb->es.f, fb->es.b);
 fprintf(opt_file, "et : %d %d\n", fb->et.f, fb->et.b);
 fprintf(opt_file, "ez : %d %d\n", fb->ez.f, fb->ez.b);
 fprintf(opt_file, "ek : %d %d\n", fb->ek.f, fb->ek.b);
 fprintf(opt_file, "em : %d %d\n", fb->em.f, fb->em.b);
 fprintf(opt_file, "hh : %d %d\n", fb->hh.f, fb->hh.b);
 fprintf(opt_file, "hb : %d %d\n", fb->hb.f, fb->hb.b);
 fprintf(opt_file, "hm : %d %d\n", fb->hm.f, fb->hm.b);
 fprintf(opt_file, "db : %d %d\n", fb->db.f, fb->db.b);
 fprintf(opt_file, "dy : %d %d\n", fb->dy.f, fb->dy.b);
 fprintf(opt_file, "mr : %d %d\n", fb->mr.f, fb->mr.b);
 fprintf(opt_file, "ms : %d %d\n", fb->ms.f, fb->ms.b);
 fprintf(opt_file, "mt : %d %d\n", fb->mt.f, fb->mt.b);
 fprintf(opt_file, "mz : %d %d\n", fb->mz.f, fb->mz.b);
 fprintf(opt_file, "df : %d %d\n", fb->df.f, fb->df.b);
 fprintf(opt_file, "nr : %d %d\n", fb->nr.f, fb->nr.b);
 fprintf(opt_file, "ne : %d %d\n", fb->ne.f, fb->ne.b);
 fprintf(opt_file, "nt : %d %d\n", fb->nt.f, fb->nt.b);
 fprintf(opt_file, "nsnt : %d %d\n", fb->nsnt.f, fb->nsnt.b);
 fprintf(opt_file, "fr : %d %d\n", fb->fr.f, fb->fr.b);
 fprintf(opt_file, "fa : %d %d\n", fb->fa.f, fb->fa.b);
 fprintf(opt_file, "ft : %d %d\n", fb->ft.f, fb->ft.b);
 fprintf(opt_file, "fz : %d %d\n", fb->fz.f, fb->fz.b);
 fprintf(opt_file, "frft : %d %d\n", fb->frft.f, fb->frft.b);
 fprintf(opt_file, "fs : %d %d\n", fb->fs.f, fb->fs.b);
 fprintf(opt_file, "nsft : %d %d\n", fb->nsft.f, fb->nsft.b);
 fprintf(opt_file, "fsm : %d %d\n", fb->fsm.f, fb->fsm.b);
 fprintf(opt_file, "nz : %d %d\n", fb->nz.f, fb->nz.b);
 fprintf(opt_file, "ns : %d %d\n", fb->ns.f, fb->ns.b);
 fprintf(opt_file, "nm : %d %d\n", fb->nm.f, fb->nm.b);
 fprintf(opt_file, "of : %d %d\n", fb->of.f, fb->of.b);
 fprintf(opt_file, "ct : %d %d\n", fb->ct.f, fb->ct.b);
 fprintf(opt_file, "cr : %d %d\n", fb->cr.f, fb->cr.b);
 fprintf(opt_file, "ck : %d %d\n", fb->ck.f, fb->ck.b);
 fprintf(opt_file, "cp : %d %d\n", fb->cp.f, fb->cp.b);
 fprintf(opt_file, "cc : %d %d\n", fb->cc.f, fb->cc.b);
 fprintf(opt_file, "aiu : %d %d\n", fb->aiu.f, fb->aiu.b);
 fprintf(opt_file, "aim : %d %d\n", fb->aim.f, fb->aim.b);
 fprintf(opt_file, "aia : %d %d\n", fb->aia.f, fb->aia.b);
 fprintf(opt_file, "aie : %d %d\n", fb->aie.f, fb->aie.b);
 fprintf(opt_file, "du : %d %d\n", fb->du.f, fb->du.b);
 fprintf(opt_file, "dc : %d\n", fb->dc);
 fprintf(opt_file, "ws : %d\n", fb->ws);
 return 0;
}

#ifdef WPE_AI
/** How many values a provider profile joins on its line, and with the one that says it is an Ollama. */
#define E_OPT_PROVIDER_FIELDS 4
#define E_OPT_PROVIDER_FIELDS_MAX (E_OPT_PROVIDER_FIELDS + 1)

/* Parse an AIProvider config value "name|endpoint|model|cafile|protocol" (all but
 * the first two optional) and register the profile.  Splits a private copy on '|'. */
static void e_ai_read_provider(const char *value)
{
 char *buf = WpeStrdup(value ? value : ""), *f[E_OPT_PROVIDER_FIELDS_MAX], *p;
 int nf = 0;

 if (buf == NULL)
  return;
 for (p = buf; nf < E_OPT_PROVIDER_FIELDS_MAX; ) {
  f[nf++] = p;
  p = strchr(p, '|');
  if (!p) break;
  *p++ = '\0';
 }
 if (nf >= 2 && f[0][0])
  wpe_ai_provider_set(f[0], f[1], nf >= 3 ? f[2] : "", nf >= 4 ? f[3] : "",
                      nf > E_OPT_PROVIDER_FIELDS && strcmp(f[4], wpe_ai_backend_name(WPE_AI_OLLAMA)) == 0
                      ? WPE_AI_OLLAMA : WPE_AI_OPENAI);
 free(buf);
}

/**
 * e_opt_write_contain - Keep the containment keys a user wrote by hand when
 * the options are saved.
 * @opt_file: the file being written.
 *
 * Options > AI has a radio for the mode (AIContain) and no field for the other
 * keys, so a save must not drop the names a user wrote by hand: they are
 * written only when the file set them, and an environment override of the
 * session never lands in the file.
 */
static void e_opt_write_contain(FILE *opt_file)
{
 if (wpe_contain_mode_file() != WPE_CONTAIN_MODE_STANDARD)
  e_opt_put_text(opt_file, "AIContain", wpe_contain_mode_name(wpe_contain_mode_file()));
 if (!wpe_contain_lookups_file())
  e_opt_put_text(opt_file, "AIContainLookups", wpe_contain_lookups_name(wpe_contain_lookups_file()));
 if (wpe_contain_keep_names_file())
  e_opt_put_text(opt_file, "AIContainEnv", wpe_contain_keep_names_file());
 if (wpe_contain_path_allow_file())
  e_opt_put_text(opt_file, "AIContainPathAllow", wpe_contain_path_allow_file());
 if (wpe_contain_read_file())
  e_opt_put_text(opt_file, "AIContainRead", wpe_contain_read_file());
 if (wpe_contain_host_names_file())
  e_opt_put_text(opt_file, "AIHostEnv", wpe_contain_host_names_file());
 if (wpe_contain_host_read_file())
  e_opt_put_text(opt_file, "AIHostRead", wpe_contain_host_read_file());
 if (wpe_contain_host_write_file())
  e_opt_put_text(opt_file, "AIHostWrite", wpe_contain_host_write_file());
 if (wpe_contain_egress_hosts_file())
  e_opt_put_text(opt_file, "AIEgressHosts", wpe_contain_egress_hosts_file());
}

/** The key a saved provider profile is written under. */
#define E_OPT_KEY_PROVIDER "AIProvider"

/**
 * e_opt_provider_values - The values the line of the profile @p joins.
 * @p: the profile; @values: receives them, E_OPT_PROVIDER_FIELDS_MAX room.  Return: how many.
 *
 * What the user gets: an Ollama saved as a provider comes back as one.  Only such a line has the fifth value,
 * which an older editor leaves unread; every other line stays as it was.
 */
static int e_opt_provider_values(const struct wpe_ai_provider *p, const char **values)
{
 values[0] = p->name;
 values[1] = p->endpoint;
 values[2] = p->model;
 values[3] = p->cafile;
 values[4] = wpe_ai_backend_name(p->backend);
 if (p->backend == WPE_AI_OLLAMA)
  return E_OPT_PROVIDER_FIELDS_MAX;
 return E_OPT_PROVIDER_FIELDS;
}

/**
 * e_opt_write_providers - Write every saved provider profile.
 * @opt_file: the file being written.
 *
 * A profile is one line of values joined by "|".  A profile whose name,
 * address, model or certificate file holds a "|" or a control byte would be
 * read back as other values (or as another setting), so it is left as the
 * file had it and the save says so; the other profiles are saved.
 */
static int e_opt_write_providers(FILE *opt_file)
{
 int i, np = wpe_ai_provider_count(), active_left_out = 0;

 for (i = 0; i < np; i++) {
  const struct wpe_ai_provider *p = wpe_ai_provider_get(i);
  const char *fields[E_OPT_PROVIDER_FIELDS_MAX];
  int nf = e_opt_provider_values(p, fields);

  if (wpe_optline_put_joined(&e_opt_w, opt_file, E_OPT_KEY_PROVIDER, fields, nf) != 0 &&
      e_ai_provider && strcmp(p->name, e_ai_provider) == 0)
   active_left_out = 1;
 }
 return active_left_out;
}

/** e_opt_provider_fits - See edit.h. */
int e_opt_provider_fits(const char *name)
{
 const struct wpe_ai_provider *p = wpe_ai_provider_find(name);
 const char *fields[E_OPT_PROVIDER_FIELDS_MAX];
 int nf;

 if (!p)
  return 0;
 nf = e_opt_provider_values(p, fields);
 return wpe_optline_joined_ok(fields, nf);
}

/**
 * e_opt_write_provider_name - Write the profiles and then the active one's name.
 * @opt_file: the file being written.
 *
 * What the user gets: a profile that could not be saved is never the active
 * one in the file; the name the file had stays, the last one saved whole.
 */
static void e_opt_write_provider_name(FILE *opt_file)
{
 int active_left_out = e_opt_write_providers(opt_file);
 const char *name = "";

 if (active_left_out && wpe_optline_put_old(&e_opt_w, opt_file, "AIProviderName") == 0)
  return;
 if (!active_left_out && e_ai_provider)
  name = e_ai_provider;
 e_opt_put_name(opt_file, "AIProviderName", name);
}

/** e_opt_write_waits - Write the waits for a model and its tools that the user moved off their defaults. */
static void e_opt_write_waits(FILE *opt_file)
{
 /* The tool time limit is written only when the user set one, so an xwperc
    that never named it stays as it was. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_TOOL_TIMEOUT) != WPE_AI_TOOL_TIMEOUT_DEFAULT)
  fprintf(opt_file, "AIToolTimeout : %d\n", wpe_ai_cfg_int_to_save(WPE_AI_CFG_TOOL_TIMEOUT));
 /* The wait for a model's first byte follows the same rule: written only when
    the user moved it off the default, so an xwperc that never named it stays
    as it was. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_ANSWER_TIMEOUT) != WPE_AI_ANSWER_TIMEOUT_DEFAULT)
  fprintf(opt_file, "AIAnswerTimeout : %d\n",
          wpe_ai_cfg_int_to_save(WPE_AI_CFG_ANSWER_TIMEOUT));
 /* The wait between bytes of a reply that has begun: written only when set. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_LIMIT) != WPE_AI_STALL_DEFAULT)
  fprintf(opt_file, "AIStallLimit : %d\n",
          wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_LIMIT));
 /* The silence that makes the editor tell the user, and what it does when
    nobody answers: written only when set. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_NOTICE) != WPE_AI_STALL_NOTICE_DEFAULT)
  fprintf(opt_file, "AIStallNotice : %d\n",
          wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_NOTICE));
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_POLICY) != WPE_AI_LIVE_POLICY_ASK)
  e_opt_put_text(opt_file, "AIStallPolicy",
                 wpe_ai_stall_policy_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_STALL_POLICY)));
}

/** The key the address of an API key is written under. */
#define E_OPT_KEY_ADDRESS "AIKeyAddress"

/**
 * e_opt_write_key_addresses - Write which server each key without an address of its own goes to.
 * @opt_file: the file being written.
 *
 * What the user gets: after a restart a key goes where it went before and nowhere else.  A line is
 * "source|address", an empty address meaning nobody yet: always for OPENAI_API_KEY, and for a key file
 * only while the file does not name its server itself.
 */
static void e_opt_write_key_addresses(FILE *opt_file)
{
 const char *source, *address;
 int i;

 for (i = 0; (source = wpe_ai_note_at(i, &address)) != NULL; i++) {
  const char *fields[] = {source, address};

  if (strcmp(source, WPE_AI_VAR_OPENAI) == 0 || wpe_ai_key_file_lacks_address(source))
   (void) wpe_optline_put_joined(&e_opt_w, opt_file, E_OPT_KEY_ADDRESS, fields, 2);
 }
}

#ifdef WPE_AI_AGENT_HOST
/**
 * e_opt_engine_word - The word an agent engine is saved as.
 * @engine: WPE_AI_ENGINE_*.
 */
static const char *e_opt_engine_word(int engine)
{
 if (engine == WPE_AI_ENGINE_CLAUDE_HOST)
  return "claude-code";
 return "builtin";
}
#endif
#endif

static void e_opt_own_set(char **field, const char *value);

#ifdef WPE_AI
/** e_opt_read_contain - Take a setting of the assistant's containment; 0 when @option is none. */
static int e_opt_read_contain(const char *option, char *value)
{
 if (WpeStrccmp("AIContain", option) == 0)
  wpe_contain_mode_set(wpe_contain_mode_from_name(value));
 else if (WpeStrccmp("AIContainLookups", option) == 0)
  wpe_contain_lookups_set(wpe_contain_lookups_from_name(value));
 else if (WpeStrccmp("AIContainEnv", option) == 0)
  wpe_contain_keep_names_set(value);
 else if (WpeStrccmp("AIHostEnv", option) == 0)
  wpe_contain_host_names_set(value);
 else if (WpeStrccmp("AIHostRead", option) == 0)
  wpe_contain_host_read_set(value);
 else if (WpeStrccmp("AIHostWrite", option) == 0)
  wpe_contain_host_write_set(value);
 else if (WpeStrccmp("AIEgressHosts", option) == 0)
  wpe_contain_egress_hosts_set(value);
 else if (WpeStrccmp("AIContainPathAllow", option) == 0)
  wpe_contain_path_allow_set(value);
 else if (WpeStrccmp("AIContainRead", option) == 0)
  wpe_contain_read_set(value);
 else
  return 0;
 return 1;
}
#endif

int WpeReadProgramming(ECNT *cn, char *section, char *option, char *value)
{
 if (WpeStrccmp("Arguments", option) == 0)
  e_opt_own_set(&e_prog.arguments, value);
 else if (WpeStrccmp("Project", option) == 0)
  e_opt_own_set(&e_prog.project, value);
 else if (WpeStrccmp("Exedir", option) == 0)
  e_opt_own_set(&e_prog.exedir, value);
 else if (WpeStrccmp("IncludePath", option) == 0)
  e_opt_own_set(&e_prog.sys_include, value);
 else if (WpeStrccmp("Debugger", option) == 0)
  e_deb_type = atoi(value);
 else if (WpeStrccmp("DAPAdapter", option) == 0)
  e_dap_adapter = atoi(value);
#ifdef WPE_AI
 else if (WpeStrccmp("AIBackend", option) == 0)
  e_ai_backend = atoi(value);
 else if (WpeStrccmp("AIEndpoint", option) == 0) {
  free(e_ai_endpoint);
  e_ai_endpoint = WpeStrdup(value);
  wpe_ai_loaded_endpoint_set(value);
 } else if (WpeStrccmp("AIKeyAddress", option) == 0) {
  wpe_ai_note_read(value);
 } else if (WpeStrccmp("AIModel", option) == 0) {
  free(e_ai_model);
  e_ai_model = WpeStrdup(value);
 } else if (WpeStrccmp("AIModelFallback", option) == 0) {
  free(e_ai_model_fallback);
  e_ai_model_fallback = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIEditHook", option) == 0) {
  free(e_ai_edit_hook);
  e_ai_edit_hook = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIHostCommand", option) == 0) {
  free(e_ai_host_command);
  e_ai_host_command = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (e_opt_read_contain(option, value)) {
  return 0;
 } else if (WpeStrccmp("AIReadRoots", option) == 0) {
  free(e_ai_read_roots);
  e_ai_read_roots = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIHostAdapter", option) == 0) {
  e_ai_host_adapter = (WpeStrccmp(value, "text") == 0) ? WPE_AI_HOST_ADAPTER_TEXT
                                                       : WPE_AI_HOST_ADAPTER_CLAUDE;
 } else if (WpeStrccmp("AICAFile", option) == 0) {
  free(e_ai_cafile);
  e_ai_cafile = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AISearchURL", option) == 0) {
  free(e_ai_search_url);
  e_ai_search_url = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIToolTimeout", option) == 0) {
  e_ai_tool_timeout = wpe_ai_tool_timeout_from_text(value);
 } else if (WpeStrccmp("AIAnswerTimeout", option) == 0) {
  e_ai_answer_timeout = wpe_ai_answer_timeout_from_text(value);
 } else if (WpeStrccmp("AIStallLimit", option) == 0) {
  e_ai_stall_limit = wpe_ai_stall_limit_from_text(value);
 } else if (WpeStrccmp("AIStallNotice", option) == 0) {
  e_ai_stall_notice = wpe_ai_stall_notice_from_text(value);
 } else if (WpeStrccmp("AIStallPolicy", option) == 0) {
  e_ai_stall_policy = wpe_ai_stall_policy_from_name(value);
 } else if (WpeStrccmp("AIToolForm", option) == 0) {
  e_ai_tool_form = wpe_ai_tool_form_from_name(value);
 } else if (WpeStrccmp("AIAgentMaxSteps", option) == 0) {
  e_ai_agent_max_steps = wpe_ai_agent_max_steps_from_text(value);
 } else if (WpeStrccmp("AIThink", option) == 0) {
  e_ai_think = wpe_ai_think_from_name(value);
 } else if (WpeStrccmp("AIContextTokens", option) == 0) {
  e_ai_context_tokens = wpe_ai_tokens_from_text(value, 0);
 } else if (WpeStrccmp("AIMaxOutputTokens", option) == 0) {
  e_ai_max_output = wpe_ai_tokens_from_text(value, WPE_AI_OUTPUT_DEFAULT);
 } else if (WpeStrccmp("AIKeepAlive", option) == 0) {
  free(e_ai_keep_alive);
  e_ai_keep_alive = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AITemperature", option) == 0) {
  free(e_ai_temperature);
  e_ai_temperature = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIProjectInstructions", option) == 0) {
  e_ai_project_scope = wpe_ai_project_scope_from_name(value);
 } else if (WpeStrccmp("AIProjectInstructionsMax", option) == 0) {
  e_ai_project_max = wpe_ai_project_max_from_text(value);
  e_ai_project_max_named |= WPE_AI_NAMED_FILE;
 } else if (WpeStrccmp("AIProviderName", option) == 0) {
  free(e_ai_provider);
  e_ai_provider = (value && *value) ? WpeStrdup(value) : NULL;
 } else if (WpeStrccmp("AIProvider", option) == 0) {
  e_ai_read_provider(value);
 } else if (WpeStrccmp("AIPolicy", option) == 0)
  e_ai_policy = wpe_ai_policy_from_name(value);
 else if (WpeStrccmp("AIWeb", option) == 0)
  e_ai_web = wpe_ai_web_from_name(value);
#ifdef WPE_AI_AGENT_HOST
 else if (WpeStrccmp("AIAgentEngine", option) == 0)
  e_ai_agent_engine = (WpeStrccmp(value, "claude-code") == 0)
                        ? WPE_AI_ENGINE_CLAUDE_HOST : WPE_AI_ENGINE_BUILTIN;
#endif
#endif
 return 0;
}

int WpeWriteProgramming(ECNT *cn, char *section, FILE *opt_file)
{
 wpe_optline_section(&e_opt_w, section);
 e_opt_put_text(opt_file, "Arguments", e_prog.arguments);
 e_opt_put_text(opt_file, "Project", e_prog.project);
 e_opt_put_text(opt_file, "Exedir", e_prog.exedir);
 e_opt_put_text(opt_file, "IncludePath", e_prog.sys_include);
 fprintf(opt_file, "Debugger : %d\n", e_deb_type);
 fprintf(opt_file, "DAPAdapter : %d\n", e_dap_adapter);
#ifdef WPE_AI
 /* The keys an XWPE_AI_* variable can shadow are written through the config
    layer, which answers with the file's own value while the environment still
    overrides it: a one-session override never lands in xwperc. */
 fprintf(opt_file, "AIBackend : %d\n", wpe_ai_cfg_int_to_save(WPE_AI_CFG_BACKEND));
 e_opt_put_text(opt_file, "AIEndpoint", wpe_ai_cfg_str_to_save(WPE_AI_CFG_ENDPOINT));
 e_opt_write_key_addresses(opt_file);
 e_opt_put_name(opt_file, "AIModel", wpe_ai_cfg_str_to_save(WPE_AI_CFG_MODEL));
 if (e_ai_model_fallback && *e_ai_model_fallback)
  e_opt_put_name(opt_file, "AIModelFallback", e_ai_model_fallback);
 if (e_ai_edit_hook && *e_ai_edit_hook)
  e_opt_put_text(opt_file, "AIEditHook", e_ai_edit_hook);
 if (e_ai_host_command && *e_ai_host_command)
  e_opt_put_text(opt_file, "AIHostCommand", e_ai_host_command);
 /* Roots the user wrote by hand are kept when the file is rewritten; the
    editor never adds one itself. */
 if (e_ai_read_roots && *e_ai_read_roots)
  e_opt_put_text(opt_file, "AIReadRoots", e_ai_read_roots);
 e_opt_write_contain(opt_file);
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_HOST_ADAPTER) == WPE_AI_HOST_ADAPTER_TEXT)
  e_opt_put_text(opt_file, "AIHostAdapter", "text");
 e_opt_put_text(opt_file, "AICAFile", wpe_ai_cfg_str_to_save(WPE_AI_CFG_CAFILE));
 if (*wpe_ai_cfg_str_to_save(WPE_AI_CFG_SEARCH_URL))
  e_opt_put_text(opt_file, "AISearchURL", wpe_ai_cfg_str_to_save(WPE_AI_CFG_SEARCH_URL));
 e_opt_write_waits(opt_file);
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_TOOL_FORM) != WPE_AI_TOOL_FORM_TEXT)
  e_opt_put_text(opt_file, "AIToolForm",
                 wpe_ai_tool_form_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_TOOL_FORM)));
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_AGENT_MAX_STEPS) != WPE_AI_STEPS_DEFAULT)
  fprintf(opt_file, "AIAgentMaxSteps : %d\n",
          wpe_ai_cfg_int_to_save(WPE_AI_CFG_AGENT_MAX_STEPS));
 /* The window, the reply's room, the keep-alive and the temperature follow the
    same rule: written only when the user set them. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_CONTEXT_TOKENS) > 0)
  fprintf(opt_file, "AIContextTokens : %d\n", wpe_ai_cfg_int_to_save(WPE_AI_CFG_CONTEXT_TOKENS));
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_MAX_OUTPUT) != WPE_AI_OUTPUT_DEFAULT)
  fprintf(opt_file, "AIMaxOutputTokens : %d\n", wpe_ai_cfg_int_to_save(WPE_AI_CFG_MAX_OUTPUT));
 if (*wpe_ai_cfg_str_to_save(WPE_AI_CFG_KEEP_ALIVE))
  e_opt_put_text(opt_file, "AIKeepAlive", wpe_ai_cfg_str_to_save(WPE_AI_CFG_KEEP_ALIVE));
 if (*wpe_ai_cfg_str_to_save(WPE_AI_CFG_TEMPERATURE))
  e_opt_put_text(opt_file, "AITemperature", wpe_ai_cfg_str_to_save(WPE_AI_CFG_TEMPERATURE));
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_THINK) != WPE_AI_THINK_AUTO)
  e_opt_put_text(opt_file, "AIThink",
                 wpe_ai_think_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_THINK)));
 /* The same for where the project instructions go and how much of the file the
    prompt carries: written only when the user moved them off the defaults. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_PROJECT_SCOPE) != WPE_AI_PROJECT_AGENT)
  e_opt_put_text(opt_file, "AIProjectInstructions",
                 wpe_ai_project_scope_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_PROJECT_SCOPE)));
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_PROJECT_MAX) != WPE_AI_PROJECT_MAX_DEFAULT ||
     (e_ai_project_max_named & WPE_AI_NAMED_FILE))
  fprintf(opt_file, "AIProjectInstructionsMax : %d\n", wpe_ai_cfg_int_to_save(WPE_AI_CFG_PROJECT_MAX));
 e_opt_write_provider_name(opt_file);
 e_opt_put_text(opt_file, "AIPolicy", wpe_ai_policy_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_POLICY)));
 /* The web switch is written only once it has been answered (the notice's y,
    or Options > AI), so an xwperc that never named it keeps asking; and it
    goes through the config layer like every other overridable key, so a
    one-session XWPE_AI_WEB never becomes configuration on its own. */
 if (wpe_ai_cfg_int_to_save(WPE_AI_CFG_WEB) != WPE_AI_WEB_UNSET)
  e_opt_put_text(opt_file, "AIWeb", wpe_ai_web_name(wpe_ai_cfg_int_to_save(WPE_AI_CFG_WEB)));
#ifdef WPE_AI_AGENT_HOST
 e_opt_put_text(opt_file, "AIAgentEngine", e_opt_engine_word(wpe_ai_cfg_int_to_save(WPE_AI_CFG_AGENT_ENGINE)));
#endif
#endif
 return 0;
}

/** The key a language's entry names what Ctrl-F9 starts with. */
#define E_OPT_KEY_RUN "Run"

/**
 * e_opt_take_run_kind - Take the "Run" value of a language's entry.
 * @kind: the entry's kind; @value: the file's word.
 *
 * A word that names no kind leaves the entry as it was, so a misspelt key
 * never turns a language into something else.
 */
static void e_opt_take_run_kind(int *kind, const char *value)
{
 int named = e_run_kind_parse(value);

 if (named != E_RUN_KIND_UNSET)
  *kind = named;
}

/**
 * e_opt_decide_kind - Give an entry that names no Run the kind its style
 * says.
 * @p: the entry.
 */
static void e_opt_decide_kind(struct e_s_prog *p)
{
 if (p->run_kind == E_RUN_KIND_UNSET)
  p->run_kind = e_run_kind_default(p);
}

/**
 * e_opt_lang_finish - Decide the Run kind of every entry a file created.
 *
 * Called once an option file has been read to its end, when every key of
 * each language section is known: a language the editor does not build in
 * (a user's own Lua) that names no Run runs as it did before the key
 * existed, an interpreter when its CompilerSwitch is 1 and its program
 * otherwise.  An entry the editor made keeps its own kind unless the file
 * says Run: Options > Save writes CompilerSwitch for every language and no
 * Run, and must not turn Rust or Java into interpreters.
 */
static void e_opt_lang_finish(void)
{
 int i;

 for (i = 0; i < e_prog.num; i++)
  e_opt_decide_kind(e_prog.comp[i]);
 for (i = 0; i < e_opt_own_nlang; i++)
  e_opt_decide_kind(e_opt_own_lang[i]);
}

int WpeReadLanguage(ECNT *cn, char *section, char *option, char *value)
{
 int i, j;
 char *strtmp;

 for (i = 0;
   (i < e_prog.num) && (WpeStrccmp(e_prog.comp[i]->language, section + strlen(OPT_SECTION_LANGUAGE) + 1) != 0);
   i++)
  ;
 if (i == e_prog.num)
 {
  e_prog.num++;
  e_prog.comp = REALLOC(e_prog.comp, e_prog.num * sizeof(struct e_s_prog *));
  e_prog.comp[i] = calloc(1, sizeof(struct e_s_prog));
  e_prog.comp[i]->language = WpeStrdup(section + strlen(OPT_SECTION_LANGUAGE) + 1);
  e_prog.comp[i]->compiler = WpeStrdup("");
  e_prog.comp[i]->comp_str = WpeStrdup("");
  e_prog.comp[i]->libraries = WpeStrdup("");
  e_prog.comp[i]->exe_name = WpeStrdup("");
  e_prog.comp[i]->filepostfix = (char **)WpeExpArrayCreate(0, sizeof(char *), 1);
  e_prog.comp[i]->intstr = WpeStrdup("");
  e_prog.comp[i]->start_symbol = NULL;
  e_prog.comp[i]->key = '\0';
  e_prog.comp[i]->comp_sw = 0;
  e_prog.comp[i]->run_kind = E_RUN_KIND_UNSET;   /* decided when the file is read to its end */
  e_prog.comp[i]->x = 0;
 }
 if (WpeStrccmp("Compiler", option) == 0)
 {
  if (e_prog.comp[i]->compiler)
   FREE(e_prog.comp[i]->compiler);
  e_prog.comp[i]->compiler = WpeStrdup(value);
 }
 else if (WpeStrccmp("CompilerOptions", option) == 0)
 {
  if (e_prog.comp[i]->comp_str)
   FREE(e_prog.comp[i]->comp_str);
  e_prog.comp[i]->comp_str = WpeStrdup(value);
 }
 else if (WpeStrccmp("Libraries", option) == 0)
 {
  if (e_prog.comp[i]->libraries)
   FREE(e_prog.comp[i]->libraries);
  e_prog.comp[i]->libraries = WpeStrdup(value);
 }
 else if (WpeStrccmp("Executable", option) == 0)
 {
  if (e_prog.comp[i]->exe_name)
   FREE(e_prog.comp[i]->exe_name);
  e_prog.comp[i]->exe_name = WpeStrdup(value);
 }
 else if (WpeStrccmp("FileExtension", option) == 0)
 {
  for (j = WpeExpArrayGetSize(e_prog.comp[i]->filepostfix); j; j--)
   if (strcmp(e_prog.comp[i]->filepostfix[j - 1], value) == 0)
    break;
  if (j == 0)
  {
   strtmp = WpeStrdup(value);
   WpeExpArrayAdd((void **)&e_prog.comp[i]->filepostfix, &strtmp);
  }
 }
 else if (WpeStrccmp("MessageString", option) == 0)
 {
  if (e_prog.comp[i]->intstr)
   FREE(e_prog.comp[i]->intstr);
  e_prog.comp[i]->intstr = WpeValueToString(value);
 }
 else if (WpeStrccmp("Key", option) == 0)
  e_prog.comp[i]->key = value[0];
 else if (WpeStrccmp("StartSymbol", option) == 0)
 {
  if (e_prog.comp[i]->start_symbol)
   FREE(e_prog.comp[i]->start_symbol);
  e_prog.comp[i]->start_symbol = WpeStrdup(value);
 }
 else if (WpeStrccmp("CompilerSwitch", option) == 0)
  e_prog.comp[i]->comp_sw = atoi(value);
 else if (WpeStrccmp(E_OPT_KEY_RUN, option) == 0)
  e_opt_take_run_kind(&e_prog.comp[i]->run_kind, value);
 else if (WpeStrccmp("X", option) == 0)
  e_prog.comp[i]->x = atoi(value);
 return 0;
}

int WpeWriteLanguage(ECNT *cn, char *section, FILE *opt_file)
{
 int i, j;
 char *str_tmp;

 for (i = 0;
   (i < e_prog.num) && (WpeStrccmp(e_prog.comp[i]->language, section + strlen(OPT_SECTION_LANGUAGE) + 1) != 0);
   i++)
  ;
 if (i < e_prog.num)
 {
  wpe_optline_section(&e_opt_w, section);
  e_opt_put_text(opt_file, "Compiler", e_prog.comp[i]->compiler);
  e_opt_put_text(opt_file, "CompilerOptions", e_prog.comp[i]->comp_str);
  e_opt_put_text(opt_file, "Libraries", e_prog.comp[i]->libraries);
  e_opt_put_text(opt_file, "Executable", e_prog.comp[i]->exe_name);
  for (j = WpeExpArrayGetSize(e_prog.comp[i]->filepostfix); j; j--)
   e_opt_put_extra(opt_file, "FileExtension", e_prog.comp[i]->filepostfix[j - 1]);
  str_tmp = WpeStringToValue(e_prog.comp[i]->intstr);
  (void)wpe_optline_put_encoded(&e_opt_w, opt_file, "MessageString", str_tmp);
  WpeFree(str_tmp);
  if (e_prog.comp[i]->start_symbol && e_prog.comp[i]->start_symbol[0])
   e_opt_put_text(opt_file, "StartSymbol", e_prog.comp[i]->start_symbol);
  fprintf(opt_file, "CompilerSwitch : %d\n", e_prog.comp[i]->comp_sw);
  e_opt_put_text(opt_file, E_OPT_KEY_RUN, e_run_kind_name(e_run_kind_of(e_prog.comp[i])));
  e_opt_put_key_char(opt_file, "Key", e_prog.comp[i]->key);
  fprintf(opt_file, "X : %d\n", e_prog.comp[i]->x);
 }
 return 0;
}

static int e_opt_store_saved(FENSTER *f, ECNT *cn, const char *text, WpeWriteOutcome *o);
static void e_opt_save_begin(const char *path);
static void e_opt_save_end(void);
static void e_opt_say_refused(FENSTER *f);
static void e_opt_say_kept_copies(FENSTER *f);
static int e_opt_write_flags(const char *path);
static void e_opt_say_not_saved(FENSTER *f, const WpeWriteOutcome *o);
static void e_opt_bad_forgive(void);

/**
 * e_opt_file_missing - Is there no option file to read or write?
 * @cn: the editor.
 *
 * The only case is a configuration folder whose path is longer than the
 * system allows ($XDG_CONFIG_HOME of a deep folder): the editor runs with
 * its defaults rather than create and fill a folder cut from the one the
 * user named.
 * Return: 1 when there is none.
 */
int e_opt_file_missing(ECNT *cn)
{
 return(!cn || !cn->optfile || !cn->optfile[0]);
}

/**
 * e_opt_path_locked - May this user not write the option file @path or its folder?
 *
 * A link is judged by the file it leads to, as a save writes it.
 */
static int e_opt_path_locked(const char *path)
{
 char *real = realpath(path, NULL), *place = real ? real : WpeStrdup(path), *slash;
 int locked;

 if (!place) return(0);
 locked = real && access(real, W_OK) != 0;
 slash = strrchr(place, '/');
 if (!locked && slash && slash != place)
 {
  *slash = '\0';
  locked = access(place, W_OK) != 0 && errno != ENOENT;
 }
 free(place);
 return(locked);
}

/** e_opt_file_locked - See edit.h. */
int e_opt_file_locked(ECNT *cn)
{
 if (e_opt_file_missing(cn)) return(0);
 return(e_opt_path_locked(cn->optfile) || (e_opt_user_file && e_opt_path_locked(e_opt_user_file)));
}

/**
 * e_opt_say_file_missing - Say on the status row why the options are not
 * read or not saved, when there is no option file.
 * @cn: the editor; @what: E_OPT_NOT_READ or E_OPT_NOT_SAVED.
 *
 * Without it the user would find his options reset, or his changes gone,
 * with nothing telling him that the folder $XDG_CONFIG_HOME names is the
 * reason.
 * Return: 1 when it spoke (there is no option file), else 0.
 */
int e_opt_say_file_missing(ECNT *cn, const char *what)
{
 char sentence[WPE_PATH_MSG_MAX], line[WPE_PATH_MSG_MAX + 32], home[WPE_PATH_SIZE];

 if (!e_opt_file_missing(cn)) return(0);
 if (!cn || !cn->fb) return(1);
 if (wpe_user_home(home, sizeof home) != 0)
  snprintf(sentence, sizeof sentence, "no home folder is known, so there are no personal options");
 else
  wpe_path_say_too_long(sentence, sizeof sentence, "configuration folder");
 snprintf(line, sizeof line, "%s: %s", what, sentence);
 if (strcmp(what, E_OPT_NOT_READ) == 0 && cn->f[0])
 {
  e_status_say_at_start(cn->f[0], line);     /* at start: after another start line, not over it */
  return(1);
 }
 e_status_hold(line);
 e_status_paint(cn->fb, line);
 e_refresh();
 return(1);
}

/**
 * e_opt_save_languages - Write the section of every language.
 * @cn: the editor; @fp: the option file being written.
 *
 * A language whose name cannot be read back as a section name is left out
 * and the save says so, so its lines never land in another section.
 */
static void e_opt_save_languages(ECNT *cn, FILE *fp)
{
 char *str_line;
 int i;

 for (i = 0; i < e_prog.num; i++)
 {
  str_line = wpe_fmt_dup("%s/%s", OPT_SECTION_LANGUAGE, e_prog.comp[i]->language);
  if (str_line == NULL)
   continue;
  if (wpe_optline_put_header(&e_opt_w, fp, str_line) == 0)
   WpeWriteLanguage(cn, str_line, fp);
  free(str_line);
 }
}

/*   save options    */
int e_save_opt(FENSTER *f)
{
 ECNT *cn = f->ed;
 FILE *fp;
 int i;
 char *str_line, *saved_text = NULL;
 size_t saved_len = 0;
 WpeWriteOutcome o;

 if (e_opt_say_file_missing(cn, E_OPT_NOT_SAVED))
  return(-1);
 str_line = MALLOC((strlen(cn->optfile)+1)*sizeof(char));
 strcpy(str_line, cn->optfile);
 for (i = strlen(str_line); i > 0 && str_line[i] != DIRC; i--);
 str_line[i] = '\0';
 if (access(str_line, 0)) mkdir(str_line, 0700);
 FREE(str_line);
 e_opt_save_begin(cn->optfile);
 fp = open_memstream(&saved_text, &saved_len);
 if (fp == NULL)
 {
  e_opt_save_end();
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return(-1);
 }
 str_line = OPT_SECTION_GENERAL;
 (void)wpe_optline_put_header(&e_opt_w, fp, str_line);
 WpeWriteGeneral(cn, str_line, fp);
 str_line = MALLOC(strlen(OPT_SECTION_COLOR) + 10);
 strcpy(str_line, OPT_SECTION_COLOR);
 if (u_fb)
 {
  strcat(str_line, "/Term");
  (void)wpe_optline_put_header(&e_opt_w, fp, str_line);
  WpeWriteColor(cn, str_line, fp);
 }
 if (x_fb)
 {
  strcpy(str_line + strlen(OPT_SECTION_COLOR), "/X11");
  (void)wpe_optline_put_header(&e_opt_w, fp, str_line);
  WpeWriteColor(cn, str_line, fp);
 }
 FREE(str_line);
 str_line = OPT_SECTION_PROGRAMMING;
 (void)wpe_optline_put_header(&e_opt_w, fp, str_line);
 WpeWriteProgramming(cn, str_line, fp);
 e_opt_save_languages(cn, fp);
 if (fclose(fp) != 0 || saved_text == NULL)
 {
  free(saved_text);
  e_opt_save_end();
  e_error(e_msg[ERR_LOWMEM], 0, f->fb);
  return(-1);
 }
 /* The files are written whole beside the old ones and take their place only
    when all of them are on the disk: a disk that fills up never leaves the
    options cut, the old file is as it was and the user is told why. */
 if (e_opt_store_saved(f, cn, saved_text, &o) != 0)
 {
  free(saved_text);
  e_opt_save_end();
  e_opt_say_not_saved(f, &o);
  e_opt_say_kept_copies(f);
  return(-1);
 }
 free(saved_text);
 e_opt_bad_forgive();
 e_opt_say_refused(f);
 e_opt_save_end();
 return 0;
}

/* The values the start folder's xwperc gave InfoDir and DAPAdapter, kept to
   be compared with the ones in force once the user's own file is read. */
static struct {
 int info_seen;
 char info[WPE_PATH_SIZE];
 int dap_seen;
 char dap[WPE_FMT_INT_ROOM + 1];
} e_opt_folder_gave;

/**
 * e_opt_remember_folder_value - Keep what a start folder set for a key it may not.
 * @option/@value: the key and its value.
 */
static void e_opt_remember_folder_value(const char *option, const char *value)
{
 if (WpeStrccmp("InfoDir", option) == 0)
 {
  e_opt_folder_gave.info_seen = WPE_FMT_WHOLE(e_opt_folder_gave.info, "%s", value) == WPE_FMT_OK;
 }
 else if (WpeStrccmp("DAPAdapter", option) == 0)
 {
  e_opt_folder_gave.dap_seen = WPE_FMT_WHOLE(e_opt_folder_gave.dap, "%s", value) == WPE_FMT_OK;
 }
}

/**
 * e_opt_unsay_key - Take a key name off the list of keys the folder may not set.
 * @option: the key.
 */
static void e_opt_unsay_key(const char *option)
{
 const char *p = e_opt_ignored_keys;
 size_t n, k, kept = 0, olen = strlen(option);

 /* The list only shrinks, so it is rebuilt in its own storage. */
 while (*p)
 {
  while (*p == ' ') p++;
  n = strcspn(p, " ");
  if (n == 0) break;
  if (n == olen && strncasecmp(p, option, n) == 0)
  {
   p += n;
   continue;
  }
  if (kept > 0) e_opt_ignored_keys[kept++] = ' ';
  for (k = 0; k < n; k++)
   e_opt_ignored_keys[kept++] = p[k];
  p += n;
 }
 e_opt_ignored_keys[kept] = '\0';
}

/**
 * e_opt_drop_equal_folder_keys - Say nothing of a folder value the user already has.
 *
 * What the user gets: an xwperc an older editor saved in a folder holds
 * InfoDir and DAPAdapter with the user's own values; only a value that
 * differs from the one in force is said not to apply.
 */
static void e_opt_drop_equal_folder_keys(void)
{
 if (e_opt_folder_gave.info_seen && info_file && strcmp(info_file, e_opt_folder_gave.info) == 0)
  e_opt_unsay_key("InfoDir");
 if (e_opt_folder_gave.dap_seen)
 {
  char now[WPE_FMT_INT_ROOM + 1];

  if (WPE_FMT_WHOLE(now, "%d", e_dap_adapter) == WPE_FMT_OK && strcmp(now, e_opt_folder_gave.dap) == 0)
   e_opt_unsay_key("DAPAdapter");
 }
 memset(&e_opt_folder_gave, 0, sizeof e_opt_folder_gave);
}

/**
 * e_opt_note_ignored_key - Remember a user-only key the start-folder xwperc set.
 * @option: the key's name, as the file wrote it.
 *
 * Each name is kept once, in the order the file names them, so the status
 * line the user reads lists every key that did not take effect, and no key
 * twice.
 */
static void e_opt_note_ignored_key(const char *option)
{
 size_t used = strlen(e_opt_ignored_keys), len = strlen(option);
 const char *p = e_opt_ignored_keys;
 while ((p = strstr(p, option)) != NULL)
 {
  if ((p == e_opt_ignored_keys || p[-1] == ' ') && (p[len] == '\0' || p[len] == ' '))
   return;
  p += len;
 }
 if (used + len + 2 >= sizeof e_opt_ignored_keys) return;
 if (used) strcat(e_opt_ignored_keys, " ");
 strcat(e_opt_ignored_keys, option);
}

/**
 * e_opt_line_applies - Does this key of this file take effect?
 * @section/@option: the key; @mode: how the file is read (E_OPT_READ_*).
 *
 * A start-folder xwperc keeps every ordinary key (tabs, colours, the
 * compiler of a language) and loses the user-only ones, which are noted for
 * the status line; the user's own file, read after it, gives only those.
 * Return: 1 when the key is to be applied.
 */
static int e_opt_line_applies(const char *section, const char *option, int mode)
{
 int user_only;
 if (mode == E_OPT_READ_ALL) return 1;
 user_only = e_opt_key_is_user_only(section, option);
 if (mode == E_OPT_READ_USER_ONLY) return user_only;
 if (user_only) e_opt_note_ignored_key(option);
 return !user_only;
}

/**
 * e_opt_same_file - Are two names the same file on disk?
 * @a/@b: the names.
 * Return: 1 when both exist and are one file.
 */
static int e_opt_same_file(const char *a, const char *b)
{
 struct stat sa, sb;
 if (!a || !b || stat(a, &sa) != 0 || stat(b, &sb) != 0) return 0;
 return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

/**
 * e_opt_use_user_file - Name the user's own config, read after a start-folder xwperc.
 * @path: the user's own config file (malloc'd, taken), or NULL.
 *
 * Called when the editor found an xwperc in the folder it was started in and
 * reads its options from there: that file sets everything it names except
 * the user-only keys, and those come from @path, so the user's own hook,
 * engine, dial and endpoints follow him into every folder.  When the start
 * folder is the folder of the user's own file, the two are one file and it
 * is read whole.
 */
void e_opt_use_user_file(char *path)
{
 if (e_opt_user_file) FREE(e_opt_user_file);
 e_opt_user_file = path;
}

/**
 * e_opt_forget_folder - The options no longer come from a start-folder xwperc.
 */
static void e_opt_forget_folder(void)
{
 if (e_opt_folder_file) FREE(e_opt_folder_file);
 if (e_opt_folder_dir) FREE(e_opt_folder_dir);
 e_opt_folder_file = NULL;
 e_opt_folder_dir = NULL;
}

/**
 * e_opt_note_folder - Remember which start-folder xwperc the options come from.
 * @cn: the editor, whose option file is that xwperc.
 *
 * Its folder is the one the answers about its commands are kept for, and
 * only a save into that very file moves the user's own keys out of it.
 */
static void e_opt_note_folder(ECNT *cn)
{
 char *slash;

 e_opt_forget_folder();
 e_opt_folder_file = WpeStrdup(cn->optfile);
 slash = strrchr(cn->optfile, DIRC);
 if (slash == NULL)
  e_opt_folder_dir = WpeStrdup(cn->dirct);       /* a bare name is in the folder the editor is in */
 else if (slash == cn->optfile)
  e_opt_folder_dir = WpeStrdup("/");
 else
 {
  e_opt_folder_dir = WpeStrdup(cn->optfile);
  e_opt_folder_dir[slash - cn->optfile] = '\0';
 }
}

/* The folder the editor was started in, as it was at start. */
static char *e_opt_launch;

/**
 * e_opt_note_launch_dir - Remember the folder the editor was started in.
 * @dir: that folder.
 *
 * The editor reads ./xwperc there and the assistant its instructions; the
 * working folder changes for a while during each build, so the judge of
 * the assistant's writes asks this one instead.
 */
void e_opt_note_launch_dir(const char *dir)
{
 if (e_opt_launch) FREE(e_opt_launch);
 e_opt_launch = dir ? WpeStrdup(dir) : NULL;
}

/**
 * e_opt_launch_dir - The folder the editor was started in, or NULL.
 */
const char *e_opt_launch_dir(void)
{
 return(e_opt_launch);
}

/**
 * e_opt_write_flags - How an option file may be opened for writing.
 * @path: the file the options are saved to.
 * Return: WPE_WRITE_NOFOLLOW when @path is the xwperc of the folder the
 * editor was started in, else 0.
 *
 * What the user gets: the xwperc of a folder you cloned is never rewritten
 * through a link the repository committed at its name (a link to a shell
 * start-up file, say).  Your own configuration file, which a dotfiles manager
 * may link, and any file you name in the Save dialog are followed as before.
 */
static int e_opt_write_flags(const char *path)
{
 char *start;
 int same;

 if (!e_opt_launch || !path) return(0);
 start = e_mkfilename(e_opt_launch, OPTION_FILE);
 if (!start) return(0);
 same = strcmp(start, path) == 0;
 FREE(start);
 if (!same) return(0);
 if (e_opt_start_is_users_own) return(0);
 if (e_opt_user_file && strcmp(e_opt_user_file, path) == 0) return(0);
 return(WPE_WRITE_NOFOLLOW);
}

/**
 * e_opt_say_not_saved - Tell why the options were not saved.
 * @f: a window of the desktop; @o: the refusal.
 *
 * A link at the name of the start folder's xwperc has its own sentence: the
 * folder, not the disk, is the reason, and the Save dialog is the way out.
 */
static void e_opt_say_not_saved(FENSTER *f, const WpeWriteOutcome *o)
{
 char text[WPE_PATH_SIZE + 160];

 if (!o->replaced_by_link)
 {
  wpe_write_say(f, o, WPE_WRITE_THEN_NO_OPTIONS);
  return;
 }
 snprintf(text, sizeof text, E_OPT_LINK_REFUSED_FMT, o->path);
 e_message(0, text, f);
}

/**
 * e_opt_start_folder - The folder whose xwperc the options come from.
 *
 * The run sites of the program keys ask about that folder's commands; when
 * the options come from the user's own file there is nothing to ask.
 * Return: the folder, or NULL.
 */
const char *e_opt_start_folder(void)
{
 return(e_opt_folder_dir);
}

/**
 * e_opt_free_lang_list - Free a list of language entries.
 * @list/@n: the list and its length; both are cleared.
 */
static void e_opt_free_lang_list(struct e_s_prog ***list, int *n)
{
 int i;

 for (i = 0; i < *n; i++)
 {
  e_prog_entry_free((*list)[i]);
  FREE((*list)[i]);
 }
 if (*list) FREE(*list);
 *list = NULL;
 *n = 0;
}

/** e_opt_own_free_lang - Free the user's own and the built-in language entries. */
static void e_opt_own_free_lang(void)
{
 e_opt_free_lang_list(&e_opt_own_lang, &e_opt_own_nlang);
 e_opt_free_lang_list(&e_opt_built_lang, &e_opt_built_nlang);
}

/**
 * e_opt_new_lang_entry - A complete, empty entry for a language.
 * @language: its name.
 * Return: the entry (every string set, the kind undecided), or NULL.
 *
 * Complete so a copy of it (e_copy_prog) reads no missing string, and
 * e_prog_entry_free frees all of it.
 */
static struct e_s_prog *e_opt_new_lang_entry(const char *language)
{
 struct e_s_prog *p;

 if (!(p = calloc(1, sizeof *p)))
  return(NULL);
 p->language = WpeStrdup(language);
 p->compiler = WpeStrdup("");
 p->comp_str = WpeStrdup("");
 p->libraries = WpeStrdup("");
 p->exe_name = WpeStrdup("");
 p->intstr = WpeStrdup("");
 p->start_symbol = NULL;
 p->filepostfix = (char **)WpeExpArrayCreate(0, sizeof(char *), 1);
 p->run_kind = E_RUN_KIND_UNSET;   /* calloc's 0 is no kind by accident */
 p->file_switch = E_FILE_SWITCH_NONE;
 return(p);
}

/**
 * e_opt_own_find_lang - The user's own entry for a language.
 * @language: its name; @create: 1 to add an empty one when there is none.
 * Return: the entry, or NULL.
 */
static struct e_s_prog *e_opt_own_find_lang(const char *language, int create)
{
 struct e_s_prog *p, **grown;
 int i;

 for (i = 0; i < e_opt_own_nlang; i++)
  if (WpeStrccmp(e_opt_own_lang[i]->language, language) == 0)
   return(e_opt_own_lang[i]);
 if (!create)
  return(NULL);
 if (!(p = e_opt_new_lang_entry(language)))
  return(NULL);
 if (!(grown = realloc(e_opt_own_lang, (e_opt_own_nlang + 1) * sizeof *grown)))
 {
  e_prog_entry_free(p);
  free(p);
  return(NULL);
 }
 e_opt_own_lang = grown;
 e_opt_own_lang[e_opt_own_nlang++] = p;
 return(p);
}

/**
 * e_opt_own_set - Replace one field of an own entry.
 * @field: the field; @value: its new text.
 */
static void e_opt_own_set(char **field, const char *value)
{
 if (*field) FREE(*field);
 *field = WpeStrdup(value);
}

/**
 * e_opt_own_field_key - The answers' key of one value the user counts as his.
 * @scope: a language's name, or E_OPT_SCOPE_PROGRAMMING; @key: the key;
 * @out/@sz: receive "own/<scope>/<key>".
 */
void e_opt_own_field_key(const char *scope, const char *key, char *out, size_t sz)
{
 snprintf(out, sz, E_OPT_OWN_FIELD_FMT, scope, key);
}

/**
 * e_opt_note_own_field - Count one value as the user's own for its key.
 * @scope/@key: as e_opt_own_field_key; @value: the value.
 */
static void e_opt_note_own_field(const char *scope, const char *key, const char *value)
{
 char field[WPE_STARTCMD_KEY_MAX];

 if (!value)
  return;
 e_opt_own_field_key(scope, key, field, sizeof field);
 wpe_startcmd_note_own(field, value);
}

/**
 * e_opt_own_prog_index - The place of a [Programming] key a plan compares.
 * Return: its index in e_opt_own_prog_keys, or -1.
 */
static int e_opt_own_prog_index(const char *key)
{
 int i;

 for (i = 0; e_opt_own_prog_keys[i]; i++)
  if (WpeStrccmp(e_opt_own_prog_keys[i], key) == 0)
   return(i);
 return(-1);
}

/**
 * e_opt_own_prog_set - Keep the user's own value of a [Programming] key.
 * @key: the key; @value: his value.
 */
static void e_opt_own_prog_set(const char *key, const char *value)
{
 int i = e_opt_own_prog_index(key);

 if (i < 0)
  return;
 if (e_opt_own_prog[i]) FREE(e_opt_own_prog[i]);
 if (!value)
  value = "";
 e_opt_own_prog[i] = WpeStrdup(value);
}

/**
 * e_opt_own_prog_from_defaults - Start the [Programming] keys a plan compares
 * from the built-in values, each counted as the user's own.
 */
static void e_opt_own_prog_from_defaults(void)
{
 e_opt_own_prog_set("Exedir", e_prog.exedir);
 e_opt_own_prog_set("Arguments", e_prog.arguments);
 e_opt_own_prog_set("Project", e_prog.project);
 e_opt_own_prog_set("IncludePath", e_prog.sys_include);
}

/** e_opt_note_own_prog - Count the user's own [Programming] values as his. */
static void e_opt_note_own_prog(void)
{
 int i;

 for (i = 0; e_opt_own_prog_keys[i]; i++)
  e_opt_note_own_field(E_OPT_SCOPE_PROGRAMMING, e_opt_own_prog_keys[i], e_opt_own_prog[i]);
}

/**
 * e_opt_own_value - The user's own value of a [Programming] key.
 * @key: "Exedir", "Arguments", "Project" or "IncludePath".
 *
 * "Use mine" starts the action with these.
 * Return: his own value (or the built-in one) while a start-folder xwperc
 * sets the one in force, else the one in force, which is his; "" for a key
 * this list does not hold.
 */
const char *e_opt_own_value(const char *key)
{
 int i = e_opt_own_prog_index(key);

 if (i < 0)
  return("");
 if (e_opt_folder_dir && e_opt_own_prog[i])
  return(e_opt_own_prog[i]);
 if (WpeStrccmp(key, "Exedir") == 0) return(e_prog.exedir ? e_prog.exedir : "");
 if (WpeStrccmp(key, "Arguments") == 0) return(e_prog.arguments ? e_prog.arguments : "");
 if (WpeStrccmp(key, "Project") == 0) return(e_prog.project ? e_prog.project : "");
 return(e_prog.sys_include ? e_prog.sys_include : "");
}

/**
 * e_opt_value_from - Where a value in force came from, for a start plan.
 * @scope/@key: as e_opt_own_field_key; @value: the value in force.
 *
 * A value counts as the folder's only when a start-folder xwperc gives the
 * options, the value is not empty, and it is neither the user's own, nor
 * the built-in one, nor one he typed in Options this session: a saved
 * config in a folder that repeats the defaults asks nothing.
 * Return: WPE_FROM_FOLDER or WPE_FROM_USER.
 */
int e_opt_value_from(const char *scope, const char *key, const char *value)
{
 if (!e_opt_folder_dir || !value || !*value)
  return(WPE_FROM_USER);
 if (e_opt_field_is_his(scope, key, value, e_opt_folder_dir))
  return(WPE_FROM_USER);
 return(WPE_FROM_FOLDER);
}

/**
 * e_opt_field_is_his - Is a value one the user counts as his own?
 * @scope/@key: as e_opt_own_field_key; @value: the value; @folder: the
 * folder whose file holds it, or NULL.
 * Return: 1 for his own value, the built-in one, one he typed this
 * session, or one he typed in that folder before (kept in the store).
 */
int e_opt_field_is_his(const char *scope, const char *key, const char *value,
                       const char *folder)
{
 char field[WPE_STARTCMD_KEY_MAX];

 if (!value)
  return(0);
 e_opt_own_field_key(scope, key, field, sizeof field);
 if (wpe_startcmd_is_own(field, value))
  return(1);
 return(folder && wpe_startcmd_check(folder, field, value) == WPE_STARTCMD_RUN);
}

/**
 * e_opt_value_typed_in - A value the user set is his own, in a folder.
 * @scope/@key: as e_opt_own_field_key; @value: what he set; @folder: the
 * folder whose file will hold it, or NULL.
 *
 * Counted as his for this session and, kept in the store for that folder,
 * after the next start too, when the folder's file holds what he wrote.
 */
void e_opt_value_typed_in(const char *scope, const char *key, const char *value,
                          const char *folder)
{
 char field[WPE_STARTCMD_KEY_MAX];

 e_opt_note_own_field(scope, key, value);
 if (!folder || !value || !*value)
  return;
 e_opt_own_field_key(scope, key, field, sizeof field);
 wpe_startcmd_remember(folder, field, value, WPE_STARTCMD_YES);
}

/**
 * e_opt_value_typed - A value the user set in Options is his own from now on.
 * @scope/@key: as e_opt_own_field_key; @value: what he set.
 */
void e_opt_value_typed(const char *scope, const char *key, const char *value)
{
 e_opt_value_typed_in(scope, key, value, e_opt_folder_dir);
}

/**
 * e_opt_built_add - Keep a built-in language entry as it is before any
 * option file is read.
 * @entry: the language's entry in force at start.
 */
static void e_opt_built_add(struct e_s_prog *entry)
{
 struct e_s_prog *copy, **grown;

 if (!(copy = e_opt_new_lang_entry(entry->language)))
  return;
 if (!(grown = realloc(e_opt_built_lang, (e_opt_built_nlang + 1) * sizeof *grown)))
 {
  e_prog_entry_free(copy);
  free(copy);
  return;
 }
 e_copy_prog(copy, entry);
 e_opt_built_lang = grown;
 e_opt_built_lang[e_opt_built_nlang++] = copy;
}

/**
 * e_opt_own_from_defaults - Start the user's own program keys from the
 * built-in ones.
 * @cn: the editor, before any option file is read.
 *
 * A start-folder xwperc replaces the whole config, so what the user's own
 * file does not name is the built-in default; that default also runs
 * without a question, as it is the editor's own.
 */
static void e_opt_own_from_defaults(ECNT *cn)
{
 int i;

 wpe_startcmd_reset();
 e_opt_own_free_lang();
 if (e_opt_own_print) FREE(e_opt_own_print);
 e_opt_own_print = WpeStrdup(cn->print_cmd ? cn->print_cmd : "");
 e_opt_own_deb = e_deb_type;
 e_opt_named_deb = E_OPT_DEBUGGER_UNSET;
 wpe_startcmd_note_own(WPE_STARTCMD_KEY_PRINT, e_opt_own_print);
 wpe_startcmd_note_own(WPE_STARTCMD_KEY_DEBUGGER, e_deb_type_name(e_opt_own_deb));
 for (i = 0; i < e_prog.num; i++)
 {
  struct e_s_prog *p = e_opt_own_find_lang(e_prog.comp[i]->language, 1);
  if (!p)
   continue;
  e_opt_own_set(&p->compiler, e_prog.comp[i]->compiler);
  e_opt_own_set(&p->comp_str, e_prog.comp[i]->comp_str);
  e_opt_own_set(&p->libraries, e_prog.comp[i]->libraries);
  e_opt_own_set(&p->exe_name, e_prog.comp[i]->exe_name);
  p->comp_sw = e_prog.comp[i]->comp_sw;
  p->run_kind = e_run_kind_of(e_prog.comp[i]);
  e_opt_built_add(e_prog.comp[i]);
 }
 e_opt_own_prog_from_defaults();
 e_opt_note_own_prog();
}

/**
 * e_opt_language_of - The language a "[Language/<name>]" section is about.
 * @section: the section's name.
 * Return: the name, or NULL for another section.
 */
static const char *e_opt_language_of(const char *section)
{
 size_t n = strlen(OPT_SECTION_LANGUAGE);

 if (strncmp(section, OPT_SECTION_LANGUAGE, n) != 0 || !section[n])
  return(NULL);
 return(section + n + 1);
}

/**
 * e_opt_capture_own_lang - Keep one compile-line key of the user's own file.
 * @language: the section's language; @option/@value: the key.
 */
static void e_opt_capture_own_lang(const char *language, const char *option,
                                   const char *value)
{
 struct e_s_prog *p;

 if (WpeStrccmp("Compiler", option) != 0 && WpeStrccmp("CompilerOptions", option) != 0 &&
     WpeStrccmp("Libraries", option) != 0 && WpeStrccmp("Executable", option) != 0 &&
     WpeStrccmp("CompilerSwitch", option) != 0 && WpeStrccmp(E_OPT_KEY_RUN, option) != 0)
  return;
 if (!(p = e_opt_own_find_lang(language, 1)))
  return;
 if (WpeStrccmp("Compiler", option) == 0)
  e_opt_own_set(&p->compiler, value);
 else if (WpeStrccmp("CompilerOptions", option) == 0)
  e_opt_own_set(&p->comp_str, value);
 else if (WpeStrccmp("Libraries", option) == 0)
  e_opt_own_set(&p->libraries, value);
 else if (WpeStrccmp("CompilerSwitch", option) == 0)
  p->comp_sw = atoi(value);
 else if (WpeStrccmp(E_OPT_KEY_RUN, option) == 0)
  e_opt_take_run_kind(&p->run_kind, value);
 else
  e_opt_own_set(&p->exe_name, value);
}

/**
 * e_opt_capture_own - Keep a program key of the user's own file, unapplied.
 * @section/@option/@value: the key.
 *
 * Read after a start-folder xwperc: the folder's print command, compile
 * lines and debugger stay in force, and the user's own values are kept to
 * compare them with and to run when he answers "Use mine".
 */
static void e_opt_capture_own(const char *section, const char *option, const char *value)
{
 const char *language = e_opt_language_of(section);

 if (language)
  e_opt_capture_own_lang(language, option, value);
 else if (e_opt_section_is(section, OPT_SECTION_GENERAL) &&
          WpeStrccmp("PrintCmd", option) == 0)
  e_opt_own_set(&e_opt_own_print, value);
 else if (e_opt_section_is(section, OPT_SECTION_PROGRAMMING) &&
          WpeStrccmp("Debugger", option) == 0)
  e_opt_own_deb = atoi(value);
 else if (e_opt_section_is(section, OPT_SECTION_PROGRAMMING))
  e_opt_own_prog_set(option, value);
}

/**
 * e_opt_note_named - Remember the debugger a start-folder xwperc names.
 * @section/@option/@value: a key of that file.
 *
 * The debugger in force also changes by itself (a .py file picks pdb), so
 * the question is about the one the folder named, not the one in force.
 */
static void e_opt_note_named(const char *section, const char *option, const char *value)
{
 if (e_opt_section_is(section, OPT_SECTION_PROGRAMMING) &&
     WpeStrccmp("Debugger", option) == 0)
  e_opt_named_deb = atoi(value);
}

/* The Project a start-folder xwperc named that lies outside that folder, kept
   for the sentence the editor says once it can; NULL when none. */
static char *e_opt_refused_project;
static int e_opt_refused_silent;           /* its folder did not answer: where it lies is not known */

/**
 * e_opt_path_under - Is a resolved path the folder or inside it?
 * @root: a resolved folder; @path: a resolved path.
 */
static int e_opt_path_under(const char *root, const char *path)
{
 size_t len = strlen(root);

 if (len > 1 && root[len - 1] == DIRC) len--;
 if (strncmp(path, root, len) != 0) return 0;
 return len == 1 || path[len] == '\0' || path[len] == DIRC;
}

/**
 * e_opt_real_or_parent - Resolve a path whose last name may not exist yet.
 * @path: the path; @out/@n: receive the resolved path.
 * Return: 0, or -1 when it cannot be resolved, or its last name is a link that
 * leads nowhere (a project cannot be told to lie inside through one).
 */
static int e_opt_real_or_parent(const char *path, char *out, size_t n)
{
 char real[WPE_PATH_SIZE], dir[WPE_PATH_SIZE], parent[WPE_PATH_SIZE];
 const char *slash;
 struct stat st;
 size_t len;

 if (wpe_read_real_name(path, real) != NULL)
  return wpe_path_copy(out, n, real);
 if (errno == ETIMEDOUT || lstat(path, &st) == 0) return -1;
 slash = strrchr(path, DIRC);
 if (slash == NULL) return -1;
 len = slash == path ? 1 : (size_t)(slash - path);
 if (len >= sizeof dir) return -1;
 memcpy(dir, path, len);
 dir[len] = '\0';
 if (realpath(dir, parent) == NULL) return -1;
 return wpe_path_join(out, n, parent, slash + 1);
}

/**
 * e_opt_project_inside - Does a start folder's Project lie inside that folder?
 * @value: the Project as the xwperc wrote it (relative to that folder, or
 * absolute).
 * Return: 1 when its resolved path (links followed) is in the resolved start
 * folder, 0 when it is outside or cannot be told.
 */
static int e_opt_project_inside(const char *value)
{
 char root[WPE_PATH_SIZE], joined[WPE_PATH_SIZE], real[WPE_PATH_SIZE];

 if (e_opt_folder_dir == NULL || wpe_read_real_name(e_opt_folder_dir, root) == NULL) return 0;
 if (value[0] == DIRC)
 {
  if (wpe_path_copy(joined, sizeof joined, value) != 0) return 0;
 }
 else if (wpe_path_join(joined, sizeof joined, e_opt_folder_dir, value) != 0)
  return 0;
 if (e_opt_real_or_parent(joined, real, sizeof real) != 0) return 0;
 return e_opt_path_under(root, real);
}

/**
 * e_opt_project_refused - Is this line a start-folder Project outside the folder?
 * @section/@option/@value: the key of the file being read; @mode: how it is read.
 * Return: 1 when the line is not to be applied (and it is remembered for
 * e_opt_say_project_refused), else 0.
 *
 * What the user gets: a project folder you cloned cannot make the editor open
 * another of your projects by naming it in its xwperc (the conversation of
 * that project would be loaded into this folder's chat).  The project is not
 * opened and the editor says why.  A project you open yourself, or name in
 * your own configuration, is not judged here.
 */
static int e_opt_project_refused(const char *section, const char *option, const char *value,
                                 int mode)
{
 if (mode != E_OPT_READ_SHARED) return 0;
 if (!e_opt_section_is(section, OPT_SECTION_PROGRAMMING)) return 0;
 if (WpeStrccmp("Project", option) != 0 || value[0] == '\0') return 0;
 errno = 0;
 if (e_opt_project_inside(value)) return 0;
 e_opt_refused_silent = (errno == ETIMEDOUT);
 if (e_opt_refused_project) FREE(e_opt_refused_project);
 e_opt_refused_project = WpeStrdup(value);
 return 1;
}

/**
 * e_opt_say_project_refused - Say that the start folder's Project was not opened.
 * @cn: the editor.
 *
 * Shown once at start, in a box, so a project that does not open is never a
 * silent surprise.
 */
static void e_opt_say_project_refused(ECNT *cn)
{
 char *text;

 if (!e_opt_refused_project || !cn || !cn->fb) return;
 if (e_opt_refused_silent)
  text = wpe_fmt_dup(E_OPT_PROJECT_SILENT_FMT, e_opt_refused_project);
 else
  text = wpe_fmt_dup(E_OPT_PROJECT_REFUSED_FMT, e_opt_refused_project);
 if (!text) return;
 e_message(0, text, cn->f[0]);
 free(text);
 FREE(e_opt_refused_project);
 e_opt_refused_project = NULL;
}

/**
 * e_opt_note_own_values - Count what the user's own file sets as his own.
 *
 * Called once his file has been read for the keys a folder may not set,
 * so a folder whose commands are his runs them without a question.
 */
static void e_opt_note_own_values(void)
{
 wpe_startcmd_note_own(WPE_STARTCMD_KEY_PRINT, e_opt_own_print);
 wpe_startcmd_note_own(WPE_STARTCMD_KEY_DEBUGGER, e_deb_type_name(e_opt_own_deb));
 e_opt_note_own_prog();
}

/**
 * e_opt_own_print_cmd - The user's own print command.
 * @cn: the editor.
 * Return: his own (or the default) while a start-folder xwperc sets the
 * one in force, else the one in force, which is his.
 */
const char *e_opt_own_print_cmd(ECNT *cn)
{
 if (e_opt_folder_dir && e_opt_own_print)
  return(e_opt_own_print);
 return(cn->print_cmd);
}

/**
 * e_opt_own_source - The entry the user's own entry for a language starts from.
 * @language: its name.
 * Return: his own (or the default) while a start-folder xwperc sets the
 * one in force, else the entry in force, which is his; NULL when the
 * language is unknown.
 */
static const struct e_s_prog *e_opt_own_source(const char *language)
{
 int i;

 if (e_opt_folder_dir)
  return(e_opt_own_find_lang(language, 0));
 for (i = 0; i < e_prog.num; i++)
  if (WpeStrccmp(e_prog.comp[i]->language, language) == 0)
   return(e_prog.comp[i]);
 return(NULL);
}

/**
 * e_opt_own_language_for - The user's own entry for a language, as it would
 * be in force for one file.
 * @language: its name; @like: the entry in force for the file (its
 * toolchain pick is given to the copy), or NULL for none.
 * @out: receives the entry, which the caller frees with e_prog_entry_free.
 *
 * His own copy (the built-in entry plus his own file, never a folder's)
 * given the file's toolchain pick: what he would get if no folder file had
 * been read.  A ga68 file is then ga68's in his entry as in the entry in
 * force, so the editor's own pick is never read as the folder's choice, and
 * "Use mine" keeps the file's toolchain.
 * Return: 0; -1 when he has no entry for the language (@out is zeroed, so
 * freeing it is always safe).
 */
int e_opt_own_language_for(const char *language, const struct e_s_prog *like,
                           struct e_s_prog *out)
{
 const struct e_s_prog *own;

 memset(out, 0, sizeof *out);
 if (!language || !(own = e_opt_own_source(language)))
  return(-1);
 e_copy_prog(out, (struct e_s_prog *)own);
 e_prog_switch_like(out, like);
 return(0);
}

/** The room of a value a folder's key is compared with the user's own in. */
#define E_OPT_LANG_ROOM (WPE_PATH_SIZE + 64)

/**
 * e_opt_entry_has_value - Does an entry hold a value for a key?
 * @entry: the entry; @key/@value: the key and the value.
 * Return: 1 when it equals the entry's, 0 when it differs or does not fit.
 */
static int e_opt_entry_has_value(const struct e_s_prog *entry, const char *key,
                                 const char *value)
{
 char text[E_OPT_LANG_ROOM];

 if (strlen(value) + 1 >= sizeof text)
  return(0);
 if (e_prog_field_text(entry, key, text, sizeof text) != 0)
  return(0);
 return(strcmp(text, value) == 0);
}

/**
 * e_opt_built_has_value - Does the built-in entry, given the same toolchain
 * pick as @base, hold a value for a key?
 * @base: the user's entry for the file; @key/@value: the key and the value.
 * Return: 1 when it does.
 */
static int e_opt_built_has_value(const struct e_s_prog *base, const char *key,
                                 const char *value)
{
 struct e_s_prog copy;
 int i, equal = 0;

 for (i = 0; i < e_opt_built_nlang && !equal; i++)
 {
  if (WpeStrccmp(e_opt_built_lang[i]->language, base->language) != 0)
   continue;
  memset(&copy, 0, sizeof copy);
  e_copy_prog(&copy, e_opt_built_lang[i]);
  e_prog_switch_like(&copy, base);
  equal = e_opt_entry_has_value(&copy, key, value);
  e_prog_entry_free(&copy);
 }
 return(equal);
}

/**
 * e_opt_lang_value_from - Whose a value of a language's entry in force is.
 * @base: the user's entry for the file (e_opt_own_language_for), or NULL for
 * a language only the folder's file knows; @language/@key: the key as the
 * xwperc writes it; @value: the value in force.
 *
 * A folder's value is asked about only when the user would not have had it
 * anyway: the one in his own entry for this file, the built-in one given the
 * same toolchain pick, one he typed this session or answered for in this
 * folder before.  So a folder that repeats a default asks nothing, and the
 * toolchain the editor picked for a file is never the folder's.
 * Return: WPE_FROM_USER when no start-folder xwperc gives the options, the
 * value is empty, or it is his as above; else WPE_FROM_FOLDER.
 */
int e_opt_lang_value_from(const struct e_s_prog *base, const char *language,
                          const char *key, const char *value)
{
 if (!e_opt_folder_dir || !value || !*value)
  return(WPE_FROM_USER);
 if (base && e_opt_entry_has_value(base, key, value))
  return(WPE_FROM_USER);
 if (base && e_opt_built_has_value(base, key, value))
  return(WPE_FROM_USER);
 if (e_opt_field_is_his(language ? language : "", key, value, e_opt_folder_dir))
  return(WPE_FROM_USER);
 return(WPE_FROM_FOLDER);
}

/**
 * e_opt_own_debugger - The debugger the user's own config names.
 * Return: its type (the default when his file names none).
 */
int e_opt_own_debugger(void)
{
 if (e_opt_own_deb == E_OPT_DEBUGGER_UNSET)
  return(e_deb_type);
 return(e_opt_own_deb);
}

/**
 * e_opt_named_debugger - The debugger the start-folder xwperc names.
 * Return: its type, or E_OPT_DEBUGGER_UNSET when no start-folder file
 * names one or the user chose one since in Options.
 */
int e_opt_named_debugger(void)
{
 if (!e_opt_folder_dir)
  return(E_OPT_DEBUGGER_UNSET);
 return(e_opt_named_deb);
}

/**
 * e_opt_debugger_chosen - The user picked a debugger in Options.
 * @type: the one he picked.
 *
 * It is his own from now on: no question about it, in this session or,
 * once the folder's file holds it, after the next start.
 */
void e_opt_debugger_chosen(int type)
{
 e_opt_named_deb = E_OPT_DEBUGGER_UNSET;
 e_startcmd_typed(e_opt_folder_dir, WPE_STARTCMD_KEY_DEBUGGER, e_deb_type_name(type));
}

/* The lines of an option file, as read, without their newlines. */
typedef struct {
 char **line;
 int n;
} e_opt_lines;

/**
 * e_opt_read_line - Read one line of any length, without its newline.
 * @fp: the file; @has_nul: receives 1 when the line holds a NUL byte (NULL
 * when the caller does not care).
 *
 * The line is read by its length, so a NUL byte in it cannot end it early
 * and glue it to the next line: the caller is told, and can refuse it.
 * Return: the malloc'd line, or NULL at the end of the file.
 */
static char *e_opt_read_line(FILE *fp, int *has_nul)
{
 char *buf = NULL;
 size_t room = 0;
 ssize_t got = getline(&buf, &room, fp);
 if (got < 0)
 {
  free(buf);
  return NULL;
 }
 if (got > 0 && buf[got - 1] == '\n')
 {
  buf[--got] = '\0';
  /* A file saved with CR LF line ends: the CR belongs to the line end, once. */
  if (got > 0 && buf[got - 1] == '\r')
   buf[--got] = '\0';
 }
 if (has_nul)
  *has_nul = memchr(buf, '\0', (size_t)got) != NULL;
 return buf;
}

/**
 * e_opt_open_file - Open an option file for reading.
 * @path: the file; @why: receives the refusal.
 * Return: a stream over its lines, or NULL with @why set.
 *
 * What the user gets: an option file is read only when it is a regular file
 * of at most 1 MiB, so one that is a pipe or a device never makes the editor
 * wait or fill the memory, and a file cut short is never written back
 * short.  The xwperc of the folder the editor was started in is also refused
 * when it is a link: a repository can commit a link there to anything.  The
 * file the user keeps as their own, or names with -sf, may be one.
 * The stream holds the whole file, so no line can be longer than the bound.
 */
static FILE *e_opt_open_file(const char *path, WpeReadOutcome *why)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("options file");

 if (e_opt_write_flags(path) == WPE_WRITE_NOFOLLOW)
  ask = WPE_READ_ASK_FOLDER_CONFIG("options file");
 return wpe_read_stream_open(path, &ask, why);
}

/* The first option file the owner refused in this run, with the reason, held
   until the screen is up to say it (e_opt_report_refused).  A missing file is
   no refusal: the user's own file and the installed copy are looked for in
   that order as before. */
static struct {
 char *path;
 WpeReadOutcome why;
} e_opt_refused;

/* A copy an earlier save kept, found at the start (said once), and the copy
   this run's failed save kept (said with the failure). */
static char e_opt_kept_start[WPE_PATH_SIZE];
static char e_opt_kept_failed[WPE_PATH_SIZE];

/**
 * e_opt_keep_name - Remember the name of a kept copy.
 * @dst/@n: where; @name: the copy's path (too long a path remembers nothing).
 */
static void e_opt_keep_name(char *dst, size_t n, const char *name)
{
 if (wpe_fmt_whole(dst, n, "%s", name) != WPE_FMT_OK)
  dst[0] = '\0';
}

/**
 * e_opt_refused_reset - Forget the refusal of an earlier read.
 */
static void e_opt_refused_reset(void)
{
 if (e_opt_refused.path) FREE(e_opt_refused.path);
 e_opt_refused.path = NULL;
}

/**
 * e_opt_note_refused - Keep the first option file the owner refused.
 * @path: the file; @why: the refusal.
 *
 * A name that does not exist is not kept: nothing is wrong with it.
 */
static void e_opt_note_refused(const char *path, const WpeReadOutcome *why)
{
 if (e_opt_refused.path || wpe_read_outcome_missing(why)) return;
 e_opt_refused.path = WpeStrdup(path);
 e_opt_refused.why = *why;
}

/**
 * e_opt_report_refused - Say that an option file was refused, and why.
 * @cn: the editor.
 *
 * Said once at start, when the screen is up: "Cannot open options file
 * /w/xwperc: it is a link."  The options of that run are the user's own.
 */
void e_opt_report_refused(ECNT *cn)
{
 char text[WPE_PATH_SIZE + 160];

 if (e_opt_kept_start[0] != '\0')
 {
  /* The only whole copy of options an earlier save could not put in place:
     never removed, said once. */
  if (WPE_FMT_SHOWN(text, "A copy of options that an earlier save could not put in place "
                    "is kept in %s. Nothing removes it.", e_opt_kept_start) >= 0)
   e_message(0, text, cn->f[0]);
  e_opt_kept_start[0] = '\0';
 }
 if (!e_opt_refused.path) return;
 e_say_read_refused(cn->f[0], "options file", e_opt_refused.path, &e_opt_refused.why);
 e_opt_refused_reset();
}

/**
 * e_opt_lines_add - Append a line, taking it.
 * @l: the lines; @text: a malloc'd line.
 * Return: 0, or -1 out of memory (the line is then freed).
 */
static int e_opt_lines_add(e_opt_lines *l, char *text)
{
 char **grown = realloc(l->line, (size_t)(l->n + 1) * sizeof *grown);
 if (!grown) { free(text); return -1; }
 l->line = grown;
 l->line[l->n++] = text;
 return 0;
}

/**
 * e_opt_lines_add_copy - Append a copy of a line.
 * @l: the lines; @text: the line.
 * Return: 0, or -1 out of memory.
 */
static int e_opt_lines_add_copy(e_opt_lines *l, const char *text)
{
 char *copy = malloc(strlen(text) + 1);
 if (!copy) return -1;
 strcpy(copy, text);
 return e_opt_lines_add(l, copy);
}

/** e_opt_lines_free - Free every line and the list. */
static void e_opt_lines_free(e_opt_lines *l)
{
 int i;
 for (i = 0; i < l->n; i++) free(l->line[i]);
 free(l->line);
 l->line = NULL;
 l->n = 0;
}

/**
 * e_opt_lines_load - Read a whole option file.
 * @path: the file; @l: receives its lines (empty when it does not exist).
 * Return: 0, or -1 when it exists but could not be read whole (a pipe or a
 * device under the name, a link in the start folder, a file over 1 MiB): the
 * lines are then not rewritten from a part of the file.
 */
static int e_opt_lines_load(const char *path, e_opt_lines *l)
{
 WpeReadOutcome why;
 FILE *fp = e_opt_open_file(path, &why);
 char *text;
 l->line = NULL;
 l->n = 0;
 if (!fp) return wpe_read_outcome_missing(&why) ? 0 : -1;
 while ((text = e_opt_read_line(fp, NULL)) != NULL)
  if (e_opt_lines_add(l, text) < 0) { fclose(fp); return -1; }
 fclose(fp);
 return 0;
}

/* The lines the option file held before the save in progress. */
static e_opt_lines e_opt_old_file;

/** The sentence that says which settings a save could not take. */
#define E_OPT_REFUSED_FMT \
 "Not saved: %s. Its text cannot be one line of the file (a line break or another " \
 "control character, or a \"|\" in a provider), so the file keeps what it had for it. " \
 "Everything else was saved."
/* The refusal the user was last told of: the same one is said once a session. */
static char e_opt_told[WPE_OPTLINE_REFUSED_MAX];
static unsigned long e_opt_told_sig;
/** The room of that sentence: the names it lists, and the words. */
#define E_OPT_REFUSED_TEXT_MAX (WPE_OPTLINE_REFUSED_MAX + 200)

/**
 * e_opt_sweep_sides - Remove the side files an earlier editor left beside an option file.
 * @path: the option file; NULL is none.
 *
 * What the user gets: an editor that ended between the two renames of a save
 * leaves no file behind for good.  Only a name of the side-file form, a regular
 * file of the user's own and a process that is gone are removed; the file is
 * never read as options.
 */
static void e_opt_sweep_sides(const char *path)
{
 char kept[WPE_PATH_SIZE];

 if (!path || !path[0])
  return;
 if (wpe_write_aside_sweep(path, wpe_child_process_exists, kept, sizeof kept) > 0 &&
     e_opt_kept_start[0] == '\0')
  e_opt_keep_name(e_opt_kept_start, sizeof e_opt_kept_start, kept);
}

/**
 * e_opt_say_kept_copies - Say where the new options stayed whole after a save that failed.
 * @f: a window of the desktop.
 *
 * What the user gets: when a save could not put the options in place, the whole
 * new text is in a file next to it, named here, and is never removed by the editor.
 */
static void e_opt_say_kept_copies(FENSTER *f)
{
 char text[WPE_PATH_SIZE + 160];

 if (e_opt_kept_failed[0] == '\0' || !f) return;
 if (WPE_FMT_SHOWN(text, "The new options are whole in %s. Nothing else was changed.",
                   e_opt_kept_failed) >= 0)
  e_message(0, text, f);
 e_opt_kept_failed[0] = '\0';
}

/**
 * e_opt_old_user_lines - Put the user's own file first among the old lines.
 * @path: the file this save writes.
 *
 * What the user gets: when the options come from a project folder's xwperc,
 * the keys only his own file may hold (his endpoint, hook, containment) are
 * not in that file, so a refused one keeps the line in his file, and his
 * last good value is never lost to a bad one.  The folder's own lines come
 * after, so for any other key the file being written wins.
 */
static void e_opt_old_user_lines(const char *path)
{
 e_opt_lines own = {NULL, 0};
 int i;

 if (!e_opt_user_file || e_opt_same_file(e_opt_user_file, path)) return;
 if (e_opt_lines_load(e_opt_user_file, &own) != 0)
 {
  e_opt_lines_free(&own);
  return;
 }
 for (i = 0; i < own.n; i++)
  if (e_opt_lines_add_copy(&e_opt_old_file, own.line[i]) != 0) break;
 e_opt_lines_free(&own);
}

/**
 * e_opt_save_begin - Start a save: remember the file as it is.
 * @path: the option file.
 *
 * What the user gets: a setting whose text cannot be written as a line keeps
 * the value the file had, so a save never loses a good value for a bad one.
 */
static void e_opt_save_begin(const char *path)
{
 e_opt_lines folder = {NULL, 0};
 int i;

 e_opt_sweep_sides(path);
 if (e_opt_user_file)
  e_opt_sweep_sides(e_opt_user_file);
 e_opt_lines_free(&e_opt_old_file);
 e_opt_old_user_lines(path);
 if (e_opt_lines_load(path, &folder) != 0)
  e_opt_lines_free(&folder);
 for (i = 0; i < folder.n; i++)
  if (e_opt_lines_add_copy(&e_opt_old_file, folder.line[i]) != 0) break;
 e_opt_lines_free(&folder);
 wpe_optline_begin(&e_opt_w, (const char *const *)e_opt_old_file.line, e_opt_old_file.n);
}

/**
 * e_opt_save_end - End a save: let go of the old lines.
 */
static void e_opt_save_end(void)
{
 e_opt_lines_free(&e_opt_old_file);
 wpe_optline_begin(&e_opt_w, NULL, 0);
}

/**
 * e_opt_say_refused - Say which settings the save could not take.
 * @f: a window of the desktop.
 *
 * One sentence, only when a text could not be written as a line: the user
 * learns that the rest was saved and which setting kept its old value.
 */
static void e_opt_say_refused(FENSTER *f)
{
 char text[E_OPT_REFUSED_TEXT_MAX];

 if (e_opt_w.nrefused == 0)
 {
  /* A save with nothing refused: the next loss is news again. */
  e_opt_told[0] = '\0';
  e_opt_told_sig = 0;
  return;
 }
 if (!f) return;
 if (e_opt_w.sig == e_opt_told_sig && strcmp(e_opt_told, wpe_optline_refused(&e_opt_w)) == 0) return;
 if (WPE_FMT_WHOLE(e_opt_told, "%s", wpe_optline_refused(&e_opt_w)) != WPE_FMT_OK) return;
 e_opt_told_sig = e_opt_w.sig;
 if (WPE_FMT_SHOWN(text, E_OPT_REFUSED_FMT, e_opt_told) < 0) return;
 e_message(0, text, f);
}

/**
 * e_opt_line_section - The section a "[name]" line opens.
 * @text: the line; @out/@sz: receive the name.
 * Return: 1 when the line is a section header.
 */
static int e_opt_line_section(const char *text, char *out, size_t sz)
{
 const char *end;
 while (isspace((unsigned char)*text)) text++;
 if (*text != '[') return 0;
 end = strchr(text, ']');
 if (!end) return 0;
 snprintf(out, sz, "%.*s", (int)(end - text - 1), text + 1);
 return 1;
}

/**
 * e_opt_line_is_user_only - Is this "key : value" line one of the user-only keys?
 * @text: the line; @section: the section it is in.
 */
static int e_opt_line_is_user_only(const char *text, const char *section)
{
 char key[E_OPT_IGNORED_MAX];
 const char *colon, *end;
 while (isspace((unsigned char)*text)) text++;
 colon = strchr(text, ':');
 if (!colon || colon == text) return 0;
 for (end = colon; end > text && isspace((unsigned char)end[-1]); end--)
  ;
 snprintf(key, sizeof key, "%.*s", (int)(end - text), text);
 return e_opt_key_is_user_only(section, key);
}

/* The sections the user-only keys live in: each key goes back under its own. */
#define E_OPT_USER_ONLY_SECTIONS 2
static const char *const e_opt_user_only_sections[E_OPT_USER_ONLY_SECTIONS] =
 {OPT_SECTION_PROGRAMMING, OPT_SECTION_GENERAL};

/**
 * e_opt_user_only_section_index - Which of the user-only sections a name is.
 * @section: a section's name.
 * Return: its index in e_opt_user_only_sections, or -1.
 */
static int e_opt_user_only_section_index(const char *section)
{
 int s;

 for (s = 0; s < E_OPT_USER_ONLY_SECTIONS; s++)
  if (strcmp(section, e_opt_user_only_sections[s]) == 0) return s;
 return -1;
}

/**
 * e_opt_mine_line_section - The section a saved user-only line belongs in.
 * @text: the "key : value" line.
 * Return: the section's name, or NULL when the line names no user-only key.
 */
static const char *e_opt_mine_line_section(const char *line)
{
 char key[E_OPT_IGNORED_MAX];
 const char *colon, *end;

 while (isspace((unsigned char)*line)) line++;
 colon = strchr(line, ':');
 if (!colon || colon == line) return NULL;
 for (end = colon; end > line && isspace((unsigned char)end[-1]); end--)
  ;
 if ((size_t)(end - line) >= sizeof key) return NULL;
 memcpy(key, line, (size_t)(end - line));
 key[end - line] = '\0';
 return e_opt_user_only_section(key);
}

/**
 * e_opt_mine_has - Does the list hold a user-only line of a section?
 * @mine: the lines; @section: the section.
 */
static int e_opt_mine_has(const e_opt_lines *mine, const char *section)
{
 const char *own;
 int j;

 for (j = 0; j < mine->n; j++)
 {
  own = e_opt_mine_line_section(mine->line[j]);
  if (own && strcmp(own, section) == 0) return 1;
 }
 return 0;
}

/**
 * e_opt_add_mine_of - Add the user-only lines of one section.
 * @out: receives them; @mine: all the lines; @section: the section.
 * Return: 0, or -1 out of memory.
 */
static int e_opt_add_mine_of(e_opt_lines *out, const e_opt_lines *mine, const char *section)
{
 const char *own;
 int j, rc = 0;

 for (j = 0; j < mine->n && rc == 0; j++)
 {
  own = e_opt_mine_line_section(mine->line[j]);
  if (own && strcmp(own, section) == 0) rc = e_opt_lines_add_copy(out, mine->line[j]);
 }
 return rc;
}

/**
 * e_opt_split_saved - Part a saved file into the folder's keys and the user's own.
 * @saved: the lines e_save_opt wrote; @kept: receives every line but the
 * user-only keys; @mine: receives the user-only lines.
 * Return: 0, or -1 out of memory.
 */
static int e_opt_split_saved(const e_opt_lines *saved, e_opt_lines *kept, e_opt_lines *mine)
{
 char section[E_OPT_IGNORED_MAX] = "";
 int i, rc = 0;
 for (i = 0; i < saved->n && rc == 0; i++)
 {
  const char *text = saved->line[i];
  e_opt_line_section(text, section, sizeof section);
  if (e_opt_line_is_user_only(text, section))
   rc = e_opt_lines_add_copy(mine, text);
  else
   rc = e_opt_lines_add_copy(kept, text);
 }
 return rc;
}

/**
 * e_opt_merge_user_only - The user's own file with its user-only keys replaced.
 * @own: the user's file as it is; @mine: the user-only lines now in force;
 * @out: receives the new file.
 *
 * Every other line of the user's file stays as he left it.  The user-only
 * lines go right below its [Programming] header, which is added at the end
 * when the file has none.
 * Return: 0, or -1 out of memory.
 */
static int e_opt_merge_user_only(const e_opt_lines *own, const e_opt_lines *mine, e_opt_lines *out)
{
 char section[E_OPT_IGNORED_MAX] = "", header[E_OPT_IGNORED_MAX];
 int placed[E_OPT_USER_ONLY_SECTIONS] = {0, 0};
 int i, s, rc = 0;
 for (i = 0; i < own->n && rc == 0; i++)
 {
  const char *text = own->line[i];
  int opens = e_opt_line_section(text, section, sizeof section);
  if (!opens && e_opt_line_is_user_only(text, section)) continue;
  rc = e_opt_lines_add_copy(out, text);
  if (!opens) continue;
  s = e_opt_user_only_section_index(section);
  if (s < 0 || placed[s]) continue;
  rc = e_opt_add_mine_of(out, mine, e_opt_user_only_sections[s]);
  placed[s] = 1;
 }
 for (s = 0; s < E_OPT_USER_ONLY_SECTIONS && rc == 0; s++)
 {
  if (placed[s] || !e_opt_mine_has(mine, e_opt_user_only_sections[s])) continue;
  snprintf(header, sizeof header, "[%s]", e_opt_user_only_sections[s]);
  rc = e_opt_lines_add_copy(out, header);
  if (rc == 0) rc = e_opt_add_mine_of(out, mine, e_opt_user_only_sections[s]);
 }
 return rc;
}

/**
 * e_opt_say_move_failed - Say that the user's own config could not take his keys.
 * @cn: the editor.
 *
 * His hook, engine, endpoints and dial still apply until he quits, but
 * they are in no file, so he knows to save them again once his file can be
 * written.
 */
static void e_opt_say_move_failed(ECNT *cn)
{
 char line[E_OPT_IGNORED_LINE_MAX + WPE_PATH_SIZE];

 if (!cn || !cn->fb) return;
 snprintf(line, sizeof line, E_OPT_MOVE_FAILED_FMT, e_opt_user_file);
 wpe_paint_trace_say(line);
 e_status_hold(line);
 e_status_paint(cn->fb, line);
 e_refresh();
}

/**
 * e_opt_folder_mode - Is this save into a start-folder xwperc, with the user-only keys to move out?
 * @cn: the editor.
 * Return: 1 when the options came from a project folder's xwperc and a save
 * writes it.
 *
 * Saving the options (Options > Save, Ok in Options > AI, Alt-A y) writes
 * every key to the file the options came from.  When that is a project's
 * xwperc, the user's own hook, engine command, endpoints and dial would land
 * in a file he may commit and push, and would not apply there anyway.  So
 * they are taken out of it and written into the user's own file, where the
 * next start in any folder reads them; the rest of his file is kept.  They
 * leave the project's file even when his own cannot be taken in at all, so
 * they never reach a file he may push; the status line then says they were
 * not saved.  A Save As to any other file writes every key, as asked.
 */
static int e_opt_folder_mode(ECNT *cn)
{
 if (!e_opt_user_file || !e_opt_folder_file || !cn->optfile) return 0;
 /* Decided from the names: the folder's file may have gone while the editor
    ran (a branch switch removes it), and the user's own keys must still not
    land in a file of the folder. */
 return strcmp(e_opt_folder_file, cn->optfile) == 0 || e_opt_same_file(e_opt_folder_file, cn->optfile);
}

/**
 * e_opt_lines_of_text - Cut a text into its lines.
 * @body: the text; @l: receives the lines, without their line ends.
 * Return: 0, or -1 out of memory.
 */
static int e_opt_lines_of_text(const char *body, e_opt_lines *l)
{
 const char *eol;

 while (*body)
 {
  char *copy;
  size_t n;

  eol = strchr(body, '\n');
  n = eol ? (size_t)(eol - body) : strlen(body);
  copy = malloc(n + 1);
  if (!copy) return -1;
  memcpy(copy, body, n);
  copy[n] = '\0';
  if (e_opt_lines_add(l, copy) < 0) return -1;
  body += n;
  if (*body == '\n') body++;
 }
 return 0;
}

/**
 * e_opt_text_of_lines - Join lines into the text of a file, each with its line end.
 * @l: the lines.
 * Return: the malloc'd text, or NULL out of memory.
 */
static char *e_opt_text_of_lines(const e_opt_lines *l)
{
 size_t total = 1, used = 0;
 char *body;
 int i;

 for (i = 0; i < l->n; i++) total += strlen(l->line[i]) + 1;
 body = malloc(total);
 if (!body) return NULL;
 for (i = 0; i < l->n; i++)
 {
  size_t n = strlen(l->line[i]);

  memcpy(body + used, l->line[i], n);
  used += n;
  body[used++] = '\n';
 }
 body[used] = '\0';
 return body;
}

/**
 * e_opt_store_one - Write one file whole beside the old one and put it in place.
 * @path: the file; @text: its text; @o: receives the outcome.
 * Return: 0, or -1 with the old file as it was.
 */
static int e_opt_store_one(const char *path, const char *text, WpeWriteOutcome *o)
{
 WpeWriteAside a;
 int rc = wpe_write_aside_make(&a, path, e_opt_write_flags(path), text, o);

 if (rc != 0) return -1;
 rc = wpe_write_aside_commit(&a, text, o);
 if (rc != 0 && a.kept[0])
  e_opt_keep_name(e_opt_kept_failed, sizeof e_opt_kept_failed, a.kept);
 wpe_write_aside_drop(&a);
 return rc;
}

/** The Options2 an own file gets when it had none: what the editor starts with. */
#define E_OPT_DEFAULT_EDOPT (ED_SOURCE_AUTO_INDENT | ED_ERRORS_STOP_AT | ED_SYNTAX_HIGHLIGHT)

/**
 * e_opt_put_own_bit - Write the assistant's switch, as the user set it, into the lines of his own file.
 * @l: the lines of his own file, after the user-only keys were merged in;
 * @bit: 1 for on, 0 for off.
 * Return: 0, or -1 out of memory.
 *
 * Only that one bit of his own Options2 changes; a file that has no Options2
 * gets the editor's own starting value with the bit, never a number from a
 * folder.
 */
static int e_opt_put_own_bit(e_opt_lines *l, int bit)
{
 char section[E_OPT_IGNORED_MAX] = "";
 e_opt_lines out = {NULL, 0};
 const char *value;
 char *line;
 int i, at = -1, header = -1, n = E_OPT_DEFAULT_EDOPT;

 for (i = 0; i < l->n; i++)
 {
  if (e_opt_line_section(l->line[i], section, sizeof section))
  {
   if (e_opt_section_is(section, OPT_SECTION_GENERAL) && header < 0) header = i;
   continue;
  }
  value = e_opt_value_of_key(l->line[i], "Options2");
  if (value && e_opt_section_is(section, OPT_SECTION_GENERAL))
  {
   at = i;
   n = e_opt_option_number(value);
  }
 }
 n = bit ? (n | ED_AI_ENABLE) : (n & ~ED_AI_ENABLE);
 line = wpe_fmt_dup("Options2 : %d", n);
 if (line == NULL) return -1;
 if (at >= 0)
 {
  free(l->line[at]);
  l->line[at] = line;
  return 0;
 }
 for (i = 0; i < l->n; i++)
 {
  if (e_opt_lines_add_copy(&out, l->line[i]) != 0) goto fail;
  if (i == header && e_opt_lines_add_copy(&out, line) != 0) goto fail;
 }
 if (header < 0 && (e_opt_lines_add_copy(&out, "[General]") != 0 || e_opt_lines_add_copy(&out, line) != 0))
  goto fail;
 free(line);
 e_opt_lines_free(l);
 *l = out;
 return 0;
fail:
 free(line);
 e_opt_lines_free(&out);
 return -1;
}

/**
 * e_opt_store_pair - Write the folder's xwperc and the user's own file together.
 * @cn: the editor; @text: what e_save_opt wrote, every key; @o: the outcome.
 * Return: 0, or -1 when either could not be written whole (neither is touched).
 *
 * What the user gets: the keys only his own file may hold go there and the
 * rest stays in the folder's file, and both files change only when both are
 * on the disk.  When his own file cannot be taken in at all, the keys still
 * leave the folder's file and the status line says they were not saved.
 */
static int e_opt_store_pair(ECNT *cn, const char *text, WpeWriteOutcome *o)
{
 e_opt_lines saved = {NULL, 0}, kept = {NULL, 0}, mine = {NULL, 0};
 e_opt_lines own = {NULL, 0}, merged = {NULL, 0};
 WpeWriteAside user, folder;
 char *kept_text = NULL, *user_text = NULL;
 int rc = -1, user_made = 0;

 if (e_opt_lines_of_text(text, &saved) != 0 || e_opt_split_saved(&saved, &kept, &mine) != 0)
  goto done;
 kept_text = e_opt_text_of_lines(&kept);
 if (kept_text == NULL) goto done;
 if (e_opt_lines_load(e_opt_user_file, &own) == 0 &&
     e_opt_merge_user_only(&own, &mine, &merged) == 0 &&
     (!e_opt_own_say.clicked || e_opt_put_own_bit(&merged, e_opt_own_say.click_bit) == 0))
  user_text = e_opt_text_of_lines(&merged);
 if (user_text != NULL)
 {
  if (wpe_write_aside_make(&user, e_opt_user_file, 0, user_text, o) != 0) goto done;
  user_made = 1;
 }
 if (wpe_write_aside_make(&folder, cn->optfile, e_opt_write_flags(cn->optfile), kept_text, o) != 0)
  goto done;
 if (user_made && wpe_write_aside_commit(&user, user_text, o) != 0)
 {
  if (user.kept[0])
   e_opt_keep_name(e_opt_kept_failed, sizeof e_opt_kept_failed, user.kept);
  wpe_write_aside_drop(&folder);
  goto done;
 }
 if (user_made) e_opt_own_say.clicked = 0;
 rc = wpe_write_aside_commit(&folder, kept_text, o);
 if (rc != 0 && folder.kept[0])
  e_opt_keep_name(e_opt_kept_failed, sizeof e_opt_kept_failed, folder.kept);
 wpe_write_aside_drop(&folder);
 if (rc == 0 && !user_made && mine.n > 0)
  e_opt_say_move_failed(cn);
done:
 if (user_made) wpe_write_aside_drop(&user);
 free(kept_text);
 free(user_text);
 e_opt_lines_free(&own);
 e_opt_lines_free(&saved);
 e_opt_lines_free(&kept);
 e_opt_lines_free(&mine);
 e_opt_lines_free(&merged);
 return rc;
}

/**
 * e_opt_store_saved - Put the text of a save on the disk, whole or not at all.
 * @f: a window of the desktop; @cn: the editor; @text: every key;
 * @o: receives the outcome.
 * Return: 0, or -1 with the files as they were and the reason in @o.
 */
static int e_opt_store_saved(FENSTER *f, ECNT *cn, const char *text, WpeWriteOutcome *o)
{
 (void)f;
 if (e_opt_folder_mode(cn))
  return e_opt_store_pair(cn, text, o);
 return e_opt_store_one(cn->optfile, text, o);
}

/* How the option files of this run were read: the first line that could not
   be placed, how many there were in all, and whether one of them sits in a
   file the editor writes back. */
#define E_OPT_BAD_NONE 0
static struct {
 char path[WPE_PATH_SIZE];
 int line;
 int count;
 int in_saved_file;
} e_opt_bad;

/* The sentences of the box that names an unreadable line.  The file name
   has its own row; the box wraps a row at 0.8 of the screen width (see
   StringToStringArray), so a name is cut from the left only when it would
   not fit that row, less E_OPT_BAD_ROW_SLACK columns. */
#define E_OPT_BAD_BOX_FMT   "Can't read Option-File, line %d:\n%s"
#define E_OPT_BAD_MORE_FMT  "\n%d more lines could not be read"
#define E_OPT_BAD_HELD_TEXT "\nOptions are not saved at quit until this file is fixed or saved with Options > Save"
#define E_OPT_ROW_PERCENT   0.8
#define E_OPT_BAD_ROW_SLACK 4
#define E_OPT_BAD_ROW_MIN   12
/* The longest box text: the fixed sentences, two numbers and a whole path. */
#define E_OPT_BAD_BOX_MAX   (sizeof E_OPT_BAD_BOX_FMT + sizeof E_OPT_BAD_MORE_FMT + \
                             sizeof E_OPT_BAD_HELD_TEXT + 2 * WPE_FMT_INT_ROOM + WPE_PATH_SIZE)

/** e_opt_bad_reset - Forget the bad lines of an earlier read. */
static void e_opt_bad_reset(void)
{
 e_opt_bad.path[0] = '\0';
 e_opt_bad.line = E_OPT_BAD_NONE;
 e_opt_bad.count = 0;
 e_opt_bad.in_saved_file = 0;
}

/**
 * e_opt_bad_forgive - The option file was written again, whole.
 *
 * Called when a save has succeeded: the file now holds the settings in force
 * and none of the lines that could not be read, so the saves the user did
 * not ask for may write it again.
 */
static void e_opt_bad_forgive(void)
{
 e_opt_bad.in_saved_file = 0;
}

/**
 * e_opt_file_is_written_back - Does a save of the options write this file?
 * @cn: the editor; @path: a file the options were read from.
 * Return: 1 for the editor's option file and the user's own one.
 */
static int e_opt_file_is_written_back(ECNT *cn, const char *path)
{
 if (e_opt_same_file(path, cn->optfile)) return 1;
 return e_opt_user_file != NULL && e_opt_same_file(path, e_opt_user_file);
}

/**
 * e_opt_note_unreadable - Remember a line of an option file that could not be placed.
 * @cn: the editor; @path: the file; @lineno: the line's number, from 1.
 *
 * The first one names the box the user sees at start, so he can open the file
 * on that line; the count says whether more follow.  A bad line in a file the
 * editor writes back holds the quit-time save, which would otherwise rewrite
 * the file without it.
 */
static void e_opt_note_unreadable(ECNT *cn, const char *path, int lineno)
{
 if (e_opt_bad.count == 0)
 {
  snprintf(e_opt_bad.path, sizeof e_opt_bad.path, "%s", path);
  e_opt_bad.line = lineno;
 }
 e_opt_bad.count++;
 if (e_opt_file_is_written_back(cn, path))
  e_opt_bad.in_saved_file = 1;
}

/**
 * e_opt_autosave_allowed - May a save the user did not ask for write the option file?
 *
 * An option file with lines the editor could not read is left as the user
 * wrote it: a save at quit, at the first start with a new keyboard profile,
 * or after a key's choice would rewrite it from the settings in force and
 * lose those lines.  Options > Save still writes it, on purpose.
 * Return: 1 to save, 0 to leave the file.
 */
int e_opt_autosave_allowed(void)
{
 return !e_opt_bad.in_saved_file;
}

/**
 * e_opt_save_unasked - Save the options for a change the user did not ask to save.
 * @f: the editor's first window.
 *
 * The one door for every automatic save: the Autosave at quit, the keyboard
 * profile written at start, the first-run answer and the assistant's own
 * switches.  It leaves an option file with unreadable lines as it is, so a
 * typo in one line never costs the user the rest of his file.
 * Return: what e_save_opt returns, or 0 when the file was left alone.
 */
int e_opt_save_unasked(FENSTER *f)
{
 if (!e_opt_autosave_allowed()) return 0;
 return e_save_opt(f);
}

/**
 * e_opt_bad_path_room - The columns a file name gets in the box.
 * Return: what fits one wrapped row of the box on this screen.
 */
static int e_opt_bad_path_room(void)
{
 int room = (int)(E_OPT_ROW_PERCENT * MAXSCOL) - E_OPT_BAD_ROW_SLACK;
 return room < E_OPT_BAD_ROW_MIN ? E_OPT_BAD_ROW_MIN : room;
}

/**
 * e_opt_cut_path - A file name that fits a row, keeping what names the file.
 * @path: the name; @room: the cells; @out/@sz: receive it.
 *
 * Only a name wider than @room is cut: its file name stays with the folders
 * next to it, "..." stands for the folders left out, and a letter is never
 * split.
 */
static void e_opt_cut_path(const char *path, int room, char *out, size_t sz)
{
 (void)wpe_fit_path(out, sz, path, room, 0);
}

/**
 * e_opt_report_unreadable - Tell the user which option-file line could not be read.
 * @cn: the editor.
 *
 * The box names the line and the file, so a typo is found at once, says how
 * many more there are, and says when the options will not be saved at quit
 * because of it.  Every other line of the files was still read.
 */
void e_opt_report_unreadable(ECNT *cn)
{
 char path[WPE_PATH_SIZE], text[E_OPT_BAD_BOX_MAX];
 WpeFmtText box;
 e_opt_cut_path(e_opt_bad.path, e_opt_bad_path_room(), path, sizeof path);
 wpe_fmt_begin_shown(&box, text, sizeof text);
 wpe_fmt_add(&box, E_OPT_BAD_BOX_FMT, e_opt_bad.line, path);
 if (e_opt_bad.count > 1)
  wpe_fmt_add(&box, E_OPT_BAD_MORE_FMT, e_opt_bad.count - 1);
 if (e_opt_bad.in_saved_file)
  wpe_fmt_add(&box, "%s", E_OPT_BAD_HELD_TEXT);
 e_message(0, text, cn->f[0]);
}

/** What one read of an option file keeps from line to line. */
typedef struct {
 ECNT *cn;
 int mode;            /* which keys to take (E_OPT_READ_*) */
 const char *path;    /* the file, for the report */
 char *section;       /* the open [Section]'s name, or NULL */
 int skipping;        /* lines up to the next good header are not placed */
 int lineno;          /* the number of the line being read, from 1 */
 int bad;             /* lines that could not be placed in this file */
} e_opt_reader;

/**
 * e_opt_reader_reject - Count a line that cannot be placed, and go on.
 * @rd: the reader.
 */
static void e_opt_reader_reject(e_opt_reader *rd)
{
 e_opt_note_unreadable(rd->cn, rd->path, rd->lineno);
 rd->bad++;
}

/**
 * e_opt_reader_close_section - Leave the open section.
 * @rd: the reader.
 *
 * The pointer is cleared with the memory, so a line that follows can never be
 * given to a section that is gone.
 */
static void e_opt_reader_close_section(e_opt_reader *rd)
{
 WpeFree(rd->section);
 rd->section = NULL;
}

/**
 * e_opt_reader_take_header - Open the section a "[name]" line names.
 * @rd: the reader; @option: the line from its "[".
 *
 * A header that does not close is bad, and so are the lines under it up to
 * the next good header: they belong to no section, and the previous one must
 * not receive them.
 */
static void e_opt_reader_take_header(e_opt_reader *rd, char *option)
{
 char *end = strchr(option + 1, ']');
 e_opt_reader_close_section(rd);
 if (end == NULL)
 {
  rd->skipping = 1;
  e_opt_reader_reject(rd);
  return;
 }
 *end = '\0';
 rd->section = WpeStrdup(option + 1);
 rd->skipping = 0;
}

/**
 * e_opt_reader_section_index - Which reader of the section table takes a section.
 * @section: the section's name.
 * Return: the table's index, or OPTION_SECTIONS when no entry knows the name.
 */
static int e_opt_reader_section_index(const char *section)
{
 int i;
 for (i = 0; i < OPTION_SECTIONS; i++)
  if (e_opt_section_is(section, WpeSectionRead[i].section))
   break;
 return i;
}


/**
 * e_opt_value_of_key - The value of a "key : value" line, when it is that key.
 * @line: the line; @key: the key (any case).
 * Return: the value, or NULL when the line is another key.
 */
static const char *e_opt_value_of_key(const char *line, const char *key)
{
 size_t n = strlen(key);

 while (isspace((unsigned char)*line)) line++;
 if (strncasecmp(line, key, n) != 0) return NULL;
 line += n;
 while (isspace((unsigned char)*line)) line++;
 if (*line != ':') return NULL;
 for (line++; isspace((unsigned char)*line); line++)
  ;
 return line;
}

/**
 * e_opt_option_number - The number the option reader makes of an Options value.
 * @value: the value.
 * Return: what atoi gives: blanks, a sign, digits; the wrap of an int.
 *
 * The one reader of these numbers: the option file's reader and the judgement
 * of a folder's line both use it, so "+664" or "-1" cannot pass one and not
 * the other.
 */
static int e_opt_option_number(const char *value)
{
 unsigned long long n = 0;
 int negative = 0;

 while (isspace((unsigned char)*value)) value++;
 if (*value == '+' || *value == '-')
  negative = (*value++ == '-');
 for (; *value >= '0' && *value <= '9'; value++)
  n = n * 10 + (unsigned long long)(*value - '0');
 return negative ? (int)(-(long long)n) : (int)n;
}

/**
 * e_opt_scan_own_say - Read what the user's own file says about Options2.
 *
 * Done before the folder's xwperc is read, so a folder can never undo the
 * user's own no: the assistant's bit and the project instructions come from
 * his own file only.
 */
static void e_opt_scan_own_say(void)
{
 e_opt_lines own = {NULL, 0};
 char section[E_OPT_IGNORED_MAX] = "";
 const char *value;
 int i;

 memset(&e_opt_own_say, 0, sizeof e_opt_own_say);
 e_opt_own_say.options2 = -1;
 e_opt_own_say.scope = -1;
 if (!e_opt_user_file || e_opt_lines_load(e_opt_user_file, &own) != 0)
 {
  e_opt_lines_free(&own);
  return;
 }
 for (i = 0; i < own.n; i++)
 {
  const char *line = own.line[i];

  if (e_opt_line_section(line, section, sizeof section)) continue;
  value = e_opt_value_of_key(line, "Options2");
  if (value && e_opt_section_is(section, OPT_SECTION_GENERAL))
   e_opt_own_say.options2 = e_opt_option_number(value);
#ifdef WPE_AI
  value = e_opt_value_of_key(line, "AIProjectInstructions");
  if (value && e_opt_section_is(section, OPT_SECTION_PROGRAMMING))
   e_opt_own_say.scope = wpe_ai_project_scope_from_name(value);
#endif
 }
 e_opt_lines_free(&own);
}

/**
 * e_opt_apply_own_say - Take the two switches from the user's own file, unless the folder said no.
 * @cn: the editor.
 *
 * Called once the folder's xwperc is read.  What the user gets: his own file
 * decides the assistant's bit and the project instructions in every folder; a
 * folder can only say no (clear the bit, set "off") and never undo his no.
 */
static void e_opt_apply_own_say(ECNT *cn)
{
 if (e_opt_own_say.options2 >= 0 && !e_opt_own_say.folder_no_bit)
  cn->edopt = (cn->edopt & ~ED_AI_ENABLE) | (e_opt_own_say.options2 & ED_AI_ENABLE);
 else if (e_opt_own_say.folder_on_bit && !(e_opt_own_say.options2 >= 0 && (e_opt_own_say.options2 & ED_AI_ENABLE)))
  cn->edopt &= ~ED_AI_ENABLE;
#ifdef WPE_AI
 if (e_opt_own_say.scope >= 0 && !e_opt_own_say.folder_no_scope)
  e_ai_project_scope = e_opt_own_say.scope;
#endif
}

/**
 * e_opt_folder_sets_aside - Judge a key of a start folder's xwperc that may only say no.
 * @section/@option/@value: the key of the line.
 * Return: 1 when the line is not applied at all.
 *
 * What the user gets: a project folder can never turn the assistant on or its
 * instructions up where he has them off.  The assistant's bit in Options2 is
 * taken from the folder only when his own file has it too (a folder may clear
 * it); AIProjectInstructions from a folder may only be "off".  Whatever is set
 * aside is noted for the status row, which says it once.
 */
static int e_opt_folder_sets_aside(const char *section, const char *option, const char *value)
{
 int n, own_has_bit = e_opt_own_say.options2 >= 0 && (e_opt_own_say.options2 & ED_AI_ENABLE);

#ifdef WPE_AI
 /* Judged only where the reader takes the key: the same key in another
    section is read by nobody, so it can neither say yes nor no. */
 if (WpeStrccmp("AIProjectInstructions", option) == 0 &&
     e_opt_section_is(section, OPT_SECTION_PROGRAMMING))
 {
  if (wpe_ai_project_scope_from_name(value) == WPE_AI_PROJECT_OFF)
  {
   e_opt_own_say.folder_no_scope = 1;
   return 0;
  }
  e_opt_note_ignored_key(option);
  return 1;
 }
#endif
 if (WpeStrccmp("Options2", option) != 0 || !e_opt_section_is(section, OPT_SECTION_GENERAL)) return 0;
 n = e_opt_option_number(value);
 if (!(n & ED_AI_ENABLE) && own_has_bit)
  e_opt_own_say.folder_no_bit = 1;
 if ((n & ED_AI_ENABLE) && !own_has_bit)
 {
  e_opt_own_say.folder_on_bit = 1;
  e_opt_note_ignored_key(option);
 }
 return 0;
}

/**
 * e_opt_trim_mode_word - Take the blanks off the end of a containment word.
 * @option: the key; @value: its value, changed in place.
 *
 * What the user gets: "strict " with a blank (or a tab, or a CR) at its end
 * is strict, as he wrote it; a containment word never falls to a weaker mode
 * by a blank.
 */
static void e_opt_trim_mode_word(const char *option, char *value)
{
 size_t n;

 if (WpeStrccmp("AIContain", option) != 0) return;
 n = strlen(value);
 while (n > 0 && isspace((unsigned char)value[n - 1])) value[--n] = '\0';
}

/**
 * e_opt_containment_word_unknown - Is this the containment key with a word that is no mode?
 * @option/@value: the key and its value.
 * Return: 1 for AIContain with anything but strict, standard or off.
 */
static int e_opt_containment_word_unknown(const char *option, const char *value)
{
 if (WpeStrccmp("AIContain", option) != 0) return 0;
 return strcasecmp(value, "strict") != 0 && strcasecmp(value, "standard") != 0 &&
        strcasecmp(value, "off") != 0;
}

/**
 * e_opt_reader_apply - Hand one "key : value" to the open section's reader.
 * @rd: the reader; @option/@value: the key and its value.
 */
static void e_opt_reader_apply(e_opt_reader *rd, char *option, char *value)
{
 int i = e_opt_reader_section_index(rd->section);
 if (i >= OPTION_SECTIONS)
 {
  /* A section the editor does not know: its lines are not placed either. */
  e_opt_reader_close_section(rd);
  rd->skipping = 1;
  e_opt_reader_reject(rd);
  return;
 }
 if (rd->mode == E_OPT_READ_SHARED && e_opt_folder_sets_aside(rd->section, option, value))
  return;
 e_opt_trim_mode_word(option, value);
 if (rd->mode == E_OPT_READ_SHARED)
  e_opt_remember_folder_value(option, value);
 if (e_opt_containment_word_unknown(option, value))
 {
  /* The dial is never guessed: a mode that is no mode leaves the standard
     containment in force, and the box says which line it was. */
  e_opt_reader_reject(rd);
  return;
 }
 if (rd->mode == E_OPT_READ_SHARED)
  e_opt_note_named(rd->section, option, value);
 if (e_opt_line_applies(rd->section, option, rd->mode) &&
     !e_opt_project_refused(rd->section, option, value, rd->mode))
  (*WpeSectionRead[i].function)(rd->cn, rd->section, option, value);
 else if (rd->mode == E_OPT_READ_USER_ONLY)
  e_opt_capture_own(rd->section, option, value);
}

/**
 * e_opt_reader_take_option - Take one "key : value" line.
 * @rd: the reader; @option: the line, from its first non-blank byte.
 *
 * A line with no colon is bad and skipped alone.  A key before any
 * [Section] line has no section to belong to, and is reported like a line
 * the reader cannot place.
 */
static void e_opt_reader_take_option(e_opt_reader *rd, char *option)
{
 char *value = strchr(option, ':'), *key_end;
 if (value == NULL || value == option)
 {
  if (!rd->skipping) e_opt_reader_reject(rd);
  return;
 }
 for (key_end = value; key_end > option && isspace((unsigned char)key_end[-1]); key_end--)
  ;
 for (value++; isspace((unsigned char)*value); value++)
  ;
 *key_end = '\0';
 if (rd->section == NULL)
 {
  if (!rd->skipping) e_opt_reader_reject(rd);
  return;
 }
 e_opt_reader_apply(rd, option, value);
}

/**
 * e_opt_reader_take_line - Take one line of an option file, whatever it is.
 * @rd: the reader; @text: the line without its newline (changed in place).
 */
static void e_opt_reader_take_line(e_opt_reader *rd, char *text)
{
 char *option = text;
 while (isspace((unsigned char)*option)) option++;
 if (*option == '\0' || *option == '#') return;
 if (*option == '[') e_opt_reader_take_header(rd, option);
 else e_opt_reader_take_option(rd, option);
}

/**
 * e_opt_read_stream - Take the options of one open file.
 * @cn: the editor; @fp: the file; @mode: which keys to take (E_OPT_READ_*);
 * @path: the file's name, for the report.
 *
 * Every line is read whole, however long, into a buffer of its own that is
 * freed before the next, and a line that cannot be placed is counted and
 * passed over: one typo no longer drops the settings after it.  A line with a
 * NUL byte is one such line; it never runs into the one after it.  The open
 * section's name is freed once, at the end, whatever the file held.
 * Return: 0, or ERR_READ_OPF when a line was not "key : value", a header did
 * not close, or a section was unknown (e_opt_report_unreadable names it).
 */
static int e_opt_read_stream(ECNT *cn, FILE *fp, int mode, const char *path)
{
 e_opt_reader rd = {.cn = cn, .mode = mode, .path = path};
 char *text;
 int has_nul;

 while ((text = e_opt_read_line(fp, &has_nul)) != NULL)
 {
  rd.lineno++;
  if (has_nul) e_opt_reader_reject(&rd);
  else e_opt_reader_take_line(&rd, text);
  WpeFree(text);
 }
 e_opt_reader_close_section(&rd);
 return rd.bad > 0 ? ERR_READ_OPF : 0;
}

/**
 * e_opt_use_users_own_file - Leave a refused option file for the user's own.
 * @cn: the editor, whose option file was refused.
 * Return: 1 when the options now come from the user's own file, 0 when the
 * refused file already was it.
 *
 * What the user gets: after a refusal the options are their own, not the
 * installed defaults, and Save Options writes their own file and never the
 * one that was refused (a link in a cloned folder, a pipe, a device).  The
 * keys a start-folder xwperc may not set are the user's own again, as with
 * no xwperc in the folder.
 */
static int e_opt_use_users_own_file(ECNT *cn)
{
 char *own = e_xdg_config_file_or_none();

 if (own == NULL || (cn->optfile && strcmp(own, cn->optfile) == 0))
 {
  if (own) FREE(own);
  return 0;
 }
 if (cn->optfile) FREE(cn->optfile);
 cn->optfile = own;
 e_opt_use_user_file(NULL);
 e_opt_forget_folder();
 e_opt_start_is_users_own = 0;
 return 1;
}

/**
 * e_opt_open_installed - Open the option file installed with the editor.
 * @path/@sz: receive its name.
 * Return: the stream, or NULL.
 *
 * What the user gets: a first start, with no file of their own, runs on the
 * defaults the editor shipped with, and a shipped file that is somehow a pipe
 * or a device is refused like any other instead of making the start wait.
 */
static FILE *e_opt_open_installed(char *path, size_t sz)
{
 WpeReadOutcome why;
 char *file = e_mkfilename((char *)e_lib_dir(), OPTION_FILE);
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("options file");
 FILE *fp = wpe_read_stream_open(file, &ask, &why);

 snprintf(path, sz, "%s", file);
 FREE(file);
 return fp;
}

/**
 * e_opt_open_options - Open the file the options come from.
 * @cn: the editor; @path/@sz: receive the name of the file opened.
 * Return: the editor's option file; if it does not exist, the copy installed
 * with the editor; if it was refused (not ENOENT), the user's own file, and
 * failing that the installed copy; else NULL.
 *
 * A refusal is kept for e_opt_report_refused and the options then come from
 * the user's own file, never from the refused one.
 */
static FILE *e_opt_open_options(ECNT *cn, char *path, size_t sz)
{
 WpeReadOutcome why;
 FILE *fp = e_opt_open_file(cn->optfile, &why);

 if (fp != NULL)
 {
  snprintf(path, sz, "%s", cn->optfile);
  return fp;
 }
 if (!wpe_read_outcome_missing(&why))
 {
  e_opt_note_refused(cn->optfile, &why);
  if (e_opt_use_users_own_file(cn))
  {
   fp = e_opt_open_file(cn->optfile, &why);
   if (fp != NULL)
   {
    snprintf(path, sz, "%s", cn->optfile);
    return fp;
   }
   e_opt_note_refused(cn->optfile, &why);
  }
 }
 return e_opt_open_installed(path, sz);
}

/**
 * e_opt_read_user_only - Take the user-only keys from the user's own config.
 * @cn: the editor.
 *
 * After a start-folder xwperc: the hook, the engine, the dial, the web
 * switch and the endpoints the user set for himself keep applying in that
 * folder.  A missing file leaves them at their defaults; one the owner
 * refuses is said at start.
 */
static void e_opt_read_user_only(ECNT *cn)
{
 WpeReadOutcome why;
 FILE *fp = e_opt_open_file(e_opt_user_file, &why);
 if (fp == NULL)
 {
  e_opt_note_refused(e_opt_user_file, &why);
  return;
 }
 e_opt_read_stream(cn, fp, E_OPT_READ_USER_ONLY, e_opt_user_file);
 fclose(fp);
}

/**
 * e_opt_read - Read the options the editor starts with.
 * @cn: the editor.
 *
 * From the user's own config file, or one named with -sf, every key is
 * taken.  From an xwperc in the folder the editor was started in (a project
 * the user cloned, a folder the assistant can write), every key is taken
 * except the user-only ones (e_opt_user_only_keys), which come from the
 * user's own file instead; the ones it named are said once on the status
 * line (e_opt_say_ignored_keys).
 * Return: 0, or ERR_READ_OPF when a line of the file the options come from,
 * or of the user's own one, could not be read (e_opt_report_unreadable says which).
 */
int e_opt_read(ECNT *cn)
{
 FILE *fp;
 char path[WPE_PATH_SIZE];
 int mode = E_OPT_READ_ALL, err;

 e_opt_ignored_keys[0] = '\0';
 if (e_opt_refused_project) FREE(e_opt_refused_project);
 e_opt_refused_project = NULL;
 e_opt_bad_reset();
 e_opt_refused_reset();
 if (e_opt_file_missing(cn)) return 0;   /* said at start by e_opt_say_file_missing */
 e_opt_start_is_users_own = 0;
 if (e_opt_user_file && e_opt_same_file(e_opt_user_file, cn->optfile))
 {
  e_opt_start_is_users_own = 1;
  e_opt_use_user_file(NULL);
 }
 e_opt_forget_folder();
 /* The file is opened before anything is decided from it: a refusal makes
    the options the user's own, which changes what follows. */
 fp = e_opt_open_options(cn, path, sizeof path);
 if (e_opt_user_file)
 {
  mode = E_OPT_READ_SHARED;
  e_opt_scan_own_say();
  e_opt_note_folder(cn);
  e_opt_own_from_defaults(cn);
 }
 if (fp != NULL)
 {
  e_opt_read_stream(cn, fp, mode, path);
  fclose(fp);
 }
 if (e_opt_user_file)
  e_opt_read_user_only(cn);
 e_opt_lang_finish();
 if (e_opt_user_file)
 {
  e_opt_note_own_values();
  e_opt_drop_equal_folder_keys();
  e_opt_apply_own_say(cn);
 }
 e_opt_sweep_sides(cn->optfile);
 if (e_opt_user_file)
  e_opt_sweep_sides(e_opt_user_file);
 return e_opt_bad.count > 0 ? ERR_READ_OPF : 0;
}

/**
 * e_opt_ignored_line - The line about keys the start-folder xwperc may not set.
 * @buf/@n: receive it; @room: the columns the line may take.
 *
 * The long sentence says why (only your own config may); on a narrow row, or
 * when something must follow it, the short one keeps the names.  When even
 * that is too wide its end is cut with "...", so the first words, which say
 * what the line is about, are always read.  @room is counted in cells.
 * Return: E_OPT_IGNORED_NONE when no key was ignored (@buf is empty),
 * E_OPT_IGNORED_LONG, E_OPT_IGNORED_SHORT, or E_OPT_IGNORED_CUT.
 */
int e_opt_ignored_line(char *buf, size_t n, int room)
{
 char whole[E_OPT_IGNORED_LINE_MAX];

 buf[0] = '\0';
 if (!e_opt_ignored_keys[0]) return E_OPT_IGNORED_NONE;
 wpe_fmt_shown(buf, n, E_OPT_IGNORED_FMT, e_opt_ignored_keys);
 if (wpe_fit_cells(buf) <= room) return E_OPT_IGNORED_LONG;
 wpe_fmt_shown(buf, n, E_OPT_IGNORED_SHORT_FMT, e_opt_ignored_keys);
 if (wpe_fit_cells(buf) <= room) return E_OPT_IGNORED_SHORT;
 /* The short sentence still does not fit the row: it is cut, where a
    character ends, to the row's width and ends in "...". */
 WPE_FMT_SHOWN(whole, E_OPT_IGNORED_SHORT_FMT, e_opt_ignored_keys);
 (void)wpe_fit_start(buf, n, whole, room);
 return E_OPT_IGNORED_CUT;
}

/**
 * e_opt_say_ignored_keys - Tell the user which keys of the start-folder xwperc did not apply.
 * @cn: the editor.
 *
 * A project's xwperc that tries to set a hook, an engine command, the dial
 * or an endpoint has no effect, and the user would otherwise not know why
 * the setting he sees in the file is not the one in force.  The line stays
 * on the bottom row until the next key.  A Project of that file that lies
 * outside its folder and was not opened is said first, in a box
 * (e_opt_project_refused).
 */
void e_opt_say_ignored_keys(ECNT *cn)
{
 char line[E_OPT_IGNORED_LINE_MAX];
 e_opt_say_project_refused(cn);
 if (!e_opt_ignored_keys[0] || !cn || !cn->fb) return;
 e_opt_ignored_line(line, sizeof line, e_status_room());
 e_status_say_at_start(cn->f[0], line);
}

/**
 * e_opt_field_take - Take a dialog field's text into a buffer, whole.
 * @o: the dialog; @k: the index of its text field; @dst/@size: the buffer.
 *
 * Every dialog that copies a field out goes through here, so a long entry
 * is never written past a buffer smaller than the field and never cut to fit
 * it.  Where a field is sized from its buffer this cannot refuse; where it
 * does, the user is told the entry was too long instead of finding a
 * different text in the editor.
 * Return: 0, or -1 with @dst empty.
 */
int e_opt_field_take(W_OPTSTR *o, int k, char *dst, size_t size)
{
 if (!o || k < 0 || k >= o->wn || !o->wstr[k])
  return(-1);
 if (wpe_field_take(o->wstr[k]->txt, dst, size) == 0)
  return(0);
 e_input_limit_say((int)(size ? size - 1 : 0));
 return(-1);
}

/* The bytes a setting's field takes beyond the value it opens with. */
#define E_SETTING_TYPING_ROOM 4096

/**
 * e_opt_field_room - The bytes a text field holds when it opens with a value.
 * @value: the value; @typing: the bytes it takes when typed into, or
 * E_SETTING_FIELD_ROOM.
 *
 * What the user gets: a field never holds less than what is set already, and
 * a long value has room for more.  Ok writes a dialog's fields back, so a
 * field that cut a long loader line as it opened would save the cut one.
 */
static int e_opt_field_room(const char *value, int typing)
{
 size_t have = strlen(value);

 if (typing == E_SETTING_FIELD_ROOM)
  return((int)have + E_SETTING_TYPING_ROOM);
 if (have > (size_t)typing)
  return((int)have + typing);
 return(typing);
}

/**
 * e_opt_field_show - Put another value into a field of a dialog that is open.
 * @w: the field; @value: the value, or NULL for none.
 *
 * What the user gets: a pick from a list (a provider, a key) stands in the
 * field whole, however long.  Out of memory the field is left empty, which
 * reads as "nothing typed", never with a part of the value.  The field is one
 * of a setting of any length (E_SETTING_FIELD_ROOM), so it can be added to.
 */
void e_opt_field_show(W_O_WRSTR *w, const char *value)
{
 const char *text = value ? value : "";
 int room = e_opt_field_room(text, E_SETTING_FIELD_ROOM);
 char *grown;

 w->edits = 0;                                /* what stands in it now is not the user's typing */
 if (room > w->wmx)
 {
  grown = REALLOC(w->txt, (size_t)room + 1);
  if (!grown)
  {
   w->txt[0] = '\0';
   return;
  }
  w->txt = grown;
  w->wmx = room;
 }
 memcpy(w->txt, text, strlen(text) + 1);      /* the room was made for it */
}

/**
 * e_arguments_field_max - How many bytes the one-line entry window may take.
 * @size: the size of the buffer the caller keeps the answer in.
 *
 * The field's own capacity, or less when the caller's buffer is smaller, so
 * the text always fits where it is going.  A caller that keeps a path (a
 * buffer of WPE_PATH_SIZE) gets a field that takes any path the system
 * allows, so a long Info-Path or project name can be read and edited.
 */
static int e_arguments_field_max(size_t size)
{
 if (size >= (size_t)WPE_PATH_SIZE)
  return(WPE_PATH_FIELD_MAX);
 if (size > (size_t)E_ARG_FIELD_MAX)
  return(E_ARG_FIELD_MAX);
 return((int)size - 1);
}

/**
 * e_arguments_ask - The window for entering a text line.
 * @opened: the text it opens with; @room: the bytes it takes when typed into;
 * the rest: as e_add_arguments.
 * Return: the text the user left (free it), or NULL for Esc or no memory.
 */
static char *e_arguments_ask(const char *opened, int room, const char *head, FENSTER *f, int n, int sw,
                             struct dirfile **df)
{
 char *tmp = wpe_fmt_dup("%s:", head);
 char *typed = NULL;
 W_OPTSTR *o = tmp ? e_init_opt_kst(f) : NULL;

 if (!o)
 {
  FREE(tmp);
  return(NULL);
 }
 o->xa = 20;  o->ya = 4;  o->xe = 57;  o->ye = 11;
 o->bgsw = 0;
 o->name = head;
 o->crsw = AltO;
 e_add_wrstr(4, 2, 4, 3, 30, room, n, sw, tmp, (char *)opened, df, o);
 e_add_bttstr(7, 5, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(24, 5, -1, WPE_ESC, "Cancel", NULL, o);
 FREE(tmp);
 if (e_opt_kst(o) != WPE_ESC)
  typed = WpeStrdup(o->wstr[0]->txt);
 freeostr(o);
 return(typed);
}

/** e_add_arguments_whole - See edit.h. */
char *e_add_arguments_whole(const char *opened, const char *head, FENSTER *f, int n, int sw,
                            struct dirfile **df)
{
 return(e_arguments_ask(opened ? opened : "", E_SETTING_FIELD_ROOM, head, f, n, sw, df));
}

/*  window for entering a text line; the answer goes into @str of @size bytes */
int e_add_arguments(char *str, size_t size, const char *head, FENSTER *f, int n, int sw,
  struct dirfile **df)
{
 char *text;
 int taken;

 if (!str || size < 2)
  return(-1);
 text = e_arguments_ask(str, e_arguments_field_max(size), head, f, n, sw, df);
 if (!text)
  return(0);
 taken = wpe_field_take(text, str, size) == 0;
 if (!taken)
  e_input_limit_say((int)(size - 1));
 WpeFree(text);
 return(taken);
}

W_O_TXTSTR **e_add_txtstr(int x, int y, char *txt, W_OPTSTR *o)
{
 if (o->tn == 0)
  o->tstr = MALLOC(1);
 (o->tn)++;
 if (!(o->tstr = REALLOC(o->tstr, o->tn * sizeof(W_O_TXTSTR *))))
  return(NULL);
 if (!(o->tstr[o->tn-1] = MALLOC(sizeof(W_O_TXTSTR))))
  return(NULL);
 if (!(o->tstr[o->tn-1]->txt = MALLOC((strlen(txt)+1) * sizeof(char))))
  return(NULL);
 o->tstr[o->tn-1]->x = x;
 o->tstr[o->tn-1]->y = y;
 strcpy(o->tstr[o->tn-1]->txt, txt);
 o->tstr[o->tn-1]->owed = 0;
 o->tstr[o->tn-1]->old_cells = 0;
 return(o->tstr);
}

W_O_WRSTR **e_add_wrstr(int xt, int yt, int xw, int yw, int nw, int wmx,
   int nc, int sw, const char *header, char *txt, struct dirfile **df, W_OPTSTR *o)
{
 if (!txt)
  txt = "";
 wmx = e_opt_field_room(txt, wmx);
 if (o->wn == 0)
  o->wstr = MALLOC(1);
 (o->wn)++;
 if (!(o->wstr = REALLOC(o->wstr, o->wn * sizeof(W_O_WRSTR *))))
  return(NULL);
 if (!(o->wstr[o->wn-1] = MALLOC(sizeof(W_O_WRSTR))))
  return(NULL);
 if (!(o->wstr[o->wn-1]->txt = MALLOC((wmx+1) * sizeof(char))))
  return(NULL);
 if (!(o->wstr[o->wn-1]->header = MALLOC((strlen(header)+1) * sizeof(char))))
  return(NULL);
 o->wstr[o->wn-1]->xt = xt;
 o->wstr[o->wn-1]->yt = yt;
 o->wstr[o->wn-1]->xw = xw;
 o->wstr[o->wn-1]->yw = yw;
 o->wstr[o->wn-1]->nw = nw;
 o->wstr[o->wn-1]->nw_full = nw;
 o->wstr[o->wn-1]->wmx = wmx;
 o->wstr[o->wn-1]->nc = nc;
 o->wstr[o->wn-1]->sw = sw;
 o->wstr[o->wn-1]->lines_key = 0;
 o->wstr[o->wn-1]->df = df;
 o->wstr[o->wn-1]->edits = 0;
 wpe_field_memory_forget(&o->wstr[o->wn-1]->mem);
 strcpy(o->wstr[o->wn-1]->header, header);
 snprintf(o->wstr[o->wn-1]->txt, wmx + 1, "%s", txt);    /* the room is never less than the value */
 return(o->wstr);
}

W_O_NUMSTR **e_add_numstr(int xt, int yt, int xw, int yw, const WpeNumberType *type,
   int nc, int sw, char *header, int num, W_OPTSTR *o)
{
 if (o->nn == 0)
  o->nstr = MALLOC(1);
 (o->nn)++;
 if (!(o->nstr = REALLOC(o->nstr, o->nn * sizeof(W_O_NUMSTR *))))
  return(NULL);
 if (!(o->nstr[o->nn-1] = MALLOC(sizeof(W_O_NUMSTR))))
  return(NULL);
 if (!(o->nstr[o->nn-1]->header = MALLOC((strlen(header)+1) * sizeof(char))))
  return(NULL);
 o->nstr[o->nn-1]->xt = xt;
 o->nstr[o->nn-1]->yt = yt;
 o->nstr[o->nn-1]->xw = xw;
 o->nstr[o->nn-1]->yw = yw;
 o->nstr[o->nn-1]->nc = nc;
 o->nstr[o->nn-1]->sw = sw;
 wpe_field_memory_forget(&o->nstr[o->nn-1]->mem);
 e_number_field_init(o->nstr[o->nn-1], type, num);
 strcpy(o->nstr[o->nn-1]->header, header);
 return(o->nstr);
}

W_O_SSWSTR **e_add_sswstr(int x, int y, int nc, int sw, int num,
   char *header, W_OPTSTR *o)
{
 if (o->sn == 0)
  o->sstr = MALLOC(1);
 (o->sn)++;
 if (!(o->sstr = REALLOC(o->sstr, o->sn * sizeof(W_O_SSWSTR *))))
  return(NULL);
 if (!(o->sstr[o->sn-1] = MALLOC(sizeof(W_O_SSWSTR))))
  return(NULL);
 if (!(o->sstr[o->sn-1]->header = MALLOC((strlen(header)+1) * sizeof(char))))
  return(NULL);
 o->sstr[o->sn-1]->x = x;
 o->sstr[o->sn-1]->y = y;
 o->sstr[o->sn-1]->nc = nc;
 o->sstr[o->sn-1]->sw = sw;
 o->sstr[o->sn-1]->num = num;
 strcpy(o->sstr[o->sn-1]->header, header);
 return(o->sstr);
}

W_O_SPSWSTR **e_add_spswstr(int n, int x, int y, int nc, int sw,
   char *header, W_OPTSTR *o)
{
 if (n >= o->pn)
  return(NULL);
 if (n < 0)
  n = 0;
 if (o->pstr[n]->np == 0)
  o->pstr[n]->ps = MALLOC(1);
 (o->pstr[n]->np)++;
 if (!(o->pstr[n]->ps = REALLOC(o->pstr[n]->ps, o->pstr[n]->np * sizeof(W_O_SPSWSTR *))))
  return(NULL);
 if (!(o->pstr[n]->ps[o->pstr[n]->np-1] = MALLOC(sizeof(W_O_SPSWSTR))))
  return(NULL);
 if (!(o->pstr[n]->ps[o->pstr[n]->np-1]->header = MALLOC((strlen(header)+1) * sizeof(char))))
  return(NULL);
 o->pstr[n]->ps[o->pstr[n]->np-1]->x = x;
 o->pstr[n]->ps[o->pstr[n]->np-1]->y = y;
 o->pstr[n]->ps[o->pstr[n]->np-1]->nc = nc;
 o->pstr[n]->ps[o->pstr[n]->np-1]->sw = sw;
 strcpy(o->pstr[n]->ps[o->pstr[n]->np-1]->header, header);
 return(o->pstr[n]->ps);
}

W_O_PSWSTR **e_add_pswstr(int n, int x, int y, int nc, int sw, int num,
   char *header, W_OPTSTR *o)
{
 if (o->pn == 0)
  o->pstr = MALLOC(1);
 if (n >= o->pn)
 {
  n = o->pn;
  (o->pn)++;
  if (!(o->pstr = REALLOC(o->pstr, o->pn * sizeof(W_O_PSWSTR *))))
   return(NULL);
  if (!(o->pstr[o->pn-1] = MALLOC(sizeof(W_O_PSWSTR))))
   return(NULL);
  o->pstr[o->pn-1]->np = 0;
 }
 if (!e_add_spswstr(n, x, y, nc, sw, header, o))
  return(NULL);
 o->pstr[o->pn-1]->num = num;
 return(o->pstr);
}

W_O_BTTSTR **e_add_bttstr(int x, int y, int nc, int sw, char *header,
   int (*fkt)(FENSTER *f), W_OPTSTR *o)
{
 if (o->bn == 0)
  o->bstr = MALLOC(1);
 (o->bn)++;
 if (!(o->bstr = REALLOC(o->bstr, o->bn * sizeof(W_O_BTTSTR *))))
  return(NULL);
 if (!(o->bstr[o->bn-1] = MALLOC(sizeof(W_O_BTTSTR))))
  return(NULL);
 if (!(o->bstr[o->bn-1]->header = MALLOC((strlen(header)+1) * sizeof(char))))
  return(NULL);
 o->bstr[o->bn-1]->x = x;
 o->bstr[o->bn-1]->y = y;
 o->bstr[o->bn-1]->nc = nc;
 o->bstr[o->bn-1]->sw = sw;
 o->bstr[o->bn-1]->fkt = fkt;
 o->bstr[o->bn-1]->costs = 0;
 strcpy(o->bstr[o->bn-1]->header, header);
 return(o->bstr);
}

/**
 * e_opt_view_reset - Forget how far a question was scrolled and which rows of its words were in view.
 * @o: the question, whose words and buttons were just made again at their first places.
 */
void e_opt_view_reset(W_OPTSTR *o)
{
 o->vy = 0;
 o->pin_y = 0;
 o->words_only = 0;
 memset(o->words_viewed, 0, sizeof o->words_viewed);
}

/**
 * e_opt_button_costs - Say that the answer of the button with the code @sw cannot be taken back or gives
 * something of the user's away.
 * @o: the box; @sw: the button's code.
 *
 * What the user gets: a question the screen cuts takes such an answer (a Yes that approves or overwrites,
 * a No that throws away) only after every row of its words has been on the screen; Esc, Cancel and the
 * scrolling work at once.  The owner of the question knows what each answer costs.
 */
void e_opt_button_costs(W_OPTSTR *o, int sw)
{
 int i;

 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->sw == sw)
   o->bstr[i]->costs = 1;
}

/**
 * e_opt_set_button_header - Give a button of a dialog a new caption.
 * @b: the button; @text: its caption.
 *
 * The caption's room is made to the length it is given, so a caption that is
 * longer in bytes than the one the button was made with (a name in two-byte
 * letters in place of an ASCII one of the same cells) is never written past
 * the old room.
 * Return: 0, or -1 when memory is short and the old caption is kept.
 */
int e_opt_set_button_header(W_O_BTTSTR *b, const char *text)
{
 char *room = REALLOC(b->header, (strlen(text) + 1) * sizeof(char));

 if (!room)
  return(-1);
 b->header = room;
 strcpy(room, text);
 return(0);
}

int freeostr(W_OPTSTR *o)
{
 int i, j;

 if (!o)
  return(0);
 for (i = 0; i < o->tn; i++)
 {
  FREE(o->tstr[i]->txt);
  FREE(o->tstr[i]);
 }
 if (o->tn)
  FREE(o->tstr);
 for (i = 0; i < o->wn; i++)
 {
  FREE(o->wstr[i]->txt);
  FREE(o->wstr[i]->header);
  FREE(o->wstr[i]);
 }
 if (o->wn)
  FREE(o->wstr);
 for (i = 0; i < o->nn; i++)
 {
  FREE(o->nstr[i]->header);
  FREE(o->nstr[i]);
 }
 if (o->nn)
  FREE(o->nstr);
 for (i = 0; i < o->sn; i++)
 {
  FREE(o->sstr[i]->header);
  FREE(o->sstr[i]);
 }
 if (o->sn)
  FREE(o->sstr);
 for (i = 0; i < o->pn; i++)
 {
  for (j = 0; j < o->pstr[i]->np; j++)
  {
   FREE(o->pstr[i]->ps[j]->header);
   FREE(o->pstr[i]->ps[j]);
  }
  if (o->pstr[i]->np)
   FREE(o->pstr[i]->ps);
  FREE(o->pstr[i]);
 }
 if (o->pn)
  FREE(o->pstr);
 for (i = 0; i < o->bn; i++)
 {
  FREE(o->bstr[i]->header);
  FREE(o->bstr[i]);
 }
 if (o->bn)
  FREE(o->bstr);
 FREE(o);
 return(0);
}

/**
 * e_opt_free_static - Give back the words and the buttons of a dialog, and nothing else.
 * @o: the dialog.
 *
 * The parts a re-flow builds again (the rows of words, the buttons); the fields, switches and numbers
 * that hold what the user typed or chose are not touched.
 */
void e_opt_free_static(W_OPTSTR *o)
{
 int i;

 for (i = 0; i < o->tn; i++)
 {
  FREE(o->tstr[i]->txt);
  FREE(o->tstr[i]);
 }
 if (o->tn)
  FREE(o->tstr);
 o->tn = 0;
 o->tstr = NULL;
 for (i = 0; i < o->bn; i++)
 {
  FREE(o->bstr[i]->header);
  FREE(o->bstr[i]);
 }
 if (o->bn)
  FREE(o->bstr);
 o->bn = 0;
 o->bstr = NULL;
}

W_OPTSTR *e_init_opt_kst(FENSTER *f)
{
 W_OPTSTR *o = MALLOC(sizeof(W_OPTSTR));
 if (!o)
  return(NULL);
 o->clipped_answers = 0;
 o->frt = f->fb->nr.fb;
 o->frs = f->fb->ne.fb;
 o->ftt = f->fb->nt.fb;
 o->fts = f->fb->nsnt.fb;
 o->fst = f->fb->fs.fb;
 o->fss = f->fb->nsft.fb;
 o->fsa = f->fb->fsm.fb;
 o->fwt = f->fb->fr.fb;
 o->fws = f->fb->fa.fb;
 o->fbt = f->fb->nz.fb;
 o->fbs = f->fb->ns.fb;
 o->fbz = f->fb->nm.fb;
 o->tn = o->sn = o->pn = o->bn = o->wn = o->nn = 0;
 o->f = f;
 o->pic = NULL;
 o->ask = NULL;      /* a box the user types or moves in, until it asks */
 o->guarded = 0;     /* until its opener says the program opened it for him */
 o->letters_off = 0;
 o->text_typed = 0;
 o->text_full = 0;
 o->text_file[0] = '\0';
 o->guard_row = 0;
 o->reflow = NULL;
 o->reflow_ud = NULL;
 o->laid_cols = o->laid_rows = 0;
 o->laid_cut = 0;
 o->reflowed = 0;
 o->vx = o->vy = 0;
 o->focus_sw = 0;
 memset(o->words_viewed, 0, sizeof o->words_viewed);
 o->pin_y = 0;
 o->words_only = 0;
 o->after_foreign = o->not_at_once = 0;
 o->prefix_waits = 0;
 return(o);
}

/**
 * e_opt_getch - Read the next key of a box the dialog engine runs.
 * @o: the box.
 *
 * A box the user types or moves in (a dialog, a picker) keeps what he typed
 * before it appeared.  A box that asks a question (a message box) does not:
 * it carries the question, and the screen's owner drops what was typed
 * before the question was shown, so a key of the burst that opened it is
 * never its answer.
 *
 * A bracketed paste (xterm mode 2004) streams its text through the same key
 * reader as typing does.  Only a focused text field has a use for the pasted
 * characters, and it reads them itself; anywhere else in a dialog -- on a
 * checkbox, a radio, a button, in the keyboard move mode -- a pasted letter
 * would be taken as an accelerator (an "o" pressing Ok and closing the box)
 * and a pasted newline as Enter.  So while the terminal says a paste is
 * streaming, its bytes are swallowed and the first key typed after it is
 * returned.  The terminal backend clears the flag when it sees the paste's
 * end marker, so the loop ends with the paste.
 */
static void e_opt_keeps_text(W_OPTSTR *o, int c);

static int e_opt_getch(W_OPTSTR *o)
{
 extern int g_bracketed_paste;
 int c;

 do
 {
  c = wpe_paint_box_key(o->ask);
  if (g_bracketed_paste && o->letters_off)
   e_opt_keeps_text(o, c);          /* a pasted key under such a box is his text, kept */
 }
 while (g_bracketed_paste);
 return c;
}

/**
 * e_opt_box_follow - Tell the layout owner where the user put the dialog.
 * @o: the dialog, after it was moved (the keyboard mover, the mouse drag).
 *
 * The dialog keeps its new place when something floats over it and goes
 * away (the owner redraws it there), and the owner holds the background the
 * move saved, so a resize drops the right one.  A resize leaves it there
 * too, moved in only as far as it must to stay whole on the screen.
 */
void e_opt_box_follow(W_OPTSTR *o)
{
 WpeBox *box = o->box;

 if (box == NULL)
  return;
 box->pic = o->pic;
 wpe_box_move(box, o->xa - box->at.bx_left, o->ya - box->at.bx_top);
}

int e_opt_move(W_OPTSTR *o)
{
 int xa = o->xa, ya = o->ya, xe = o->xe, ye = o->ye;
 int c = 0;

 e_std_rahmen(o->xa, o->ya, o->xe, o->ye, o->name, 0, o->frt, o->frs);
 while ((c = e_opt_getch(o)) != WPE_ESC && c != WPE_CR)
 {
  switch(c)
  {
   case WPE_RESIZE:
    /* The owner laid the dialog out again at the new size: the move goes
       on from there. */
    xa = o->xa; ya = o->ya; xe = o->xe; ye = o->ye;
    e_std_rahmen(o->xa, o->ya, o->xe, o->ye, o->name, 0, o->frt, o->frs);
    break;
   case CLE:
    if (xa > 0) {  xa--; xe--;  }
    break;
   case CRI:
    if (xe < MAXSCOL-1) {  xa++; xe++;  }
    break;
   case CUP:
    if (ya > 1) {  ya--; ye--;  }
    break;
   case CDO:
    if (ye < MAXSLNS-2) {  ya++; ye++;  }
    break;
  }
  if ( xa != o->xa || ya != o->ya || xe != o->xe || ye != o->ye)
  {
   PIC *snap = e_opt_drag_snapshot(o);   /* the box as drawn at the OLD spot */
   wpe_paint_flush_hold(1);              /* the step is one picture: the desk without the box is never sent */
   o->xa = xa;
   o->ya = ya;
   o->xe = xe;
   o->ye = ye;
   o->pic = e_change_pic(o->xa, o->ya, o->xe, o->ye, o->pic, 1, o->frt);
   e_repaint_windows(o->f->ed->f[o->f->ed->mxedt]);   /* what the old place covered is the windows', not a copy of the box */
   e_opt_box_follow(o);
   if (snap != NULL)
   {  snap->a.x = o->xa;  snap->a.y = o->ya;   /* stamp it at the NEW spot */
      snap->e.x = o->xe;  snap->e.y = o->ye;
      e_close_view(snap, 2);                    /* frees snap; never reused */
   }
   wpe_paint_flush_hold(0);
   if (o->pic == NULL)                          /* the error box waits for a key: the picture is sent first */
    e_error(e_msg[ERR_LOWMEM], 1, o->f->fb);
  }
 }
 e_std_rahmen(o->xa, o->ya, o->xe, o->ye, o->name, 1, o->frt, o->frs);
 return(c);
}

int e_get_sw_cmp(int xin, int yin, int x, int y, int xmin, int ymin, int c)
{
 return
      (
      ( c == 0 && yin == y && (xin-1 <= x && xin+xmin >= x))  ||
      ((c == CDO || c == BDO || c == WPE_TAB) && yin > y && (yin < ymin ||
      (yin == ymin && xin <= x && xin > xmin)) ) ||
      ((c == CUP || c == BUP || c == WPE_BTAB) && yin < y && (yin > ymin ||
      (yin == ymin && xin <=x && xin > xmin)) ) ||
      ((c == CLE || c == CCLE) && yin == y && xin < x && xin > xmin) ||
      ((c == CRI || c == CCRI) && yin == y && xin > x && xin < xmin) );
}

/* A checkbox or radio is drawn as its 3-cell "[ ]" / "( )" glyph, a space, and
   then its label: the label starts this many cells past the glyph's column. */
#define OPT_GLYPH_WIDTH 4

/* Width of a check/radio widget's clickable strip: the "[ ]"/"( ) " glyph PLUS
   its label, so a click anywhere on "[ ] Enable AI" or "( ) Ollama" toggles it,
   not only the 3-cell glyph.  Buttons already hit-test their whole label; this
   brings the check and radio widgets in line, which is what a user expects when
   they click the text.  The label is drawn OPT_GLYPH_WIDTH cells past the glyph
   (see e_opt_draw_widgets). */
static int e_opt_glyph_hit_width(const char *header)
{
   return header ? OPT_GLYPH_WIDTH + wpe_fit_cells(header) : 2;     /* cells, not bytes: a wide letter is one cell */
}

/**
 * e_opt_logical_width - The width of a dialog as its author made it, whatever the screen cut.
 * @o: the dialog.
 */
static int e_opt_logical_width(const W_OPTSTR *o)
{
 return(o->box != NULL ? o->box->place.w : o->xe - o->xa + 1);
}

/** e_opt_logical_height - The height of a dialog as its author made it, whatever the screen cut. */
static int e_opt_logical_height(const W_OPTSTR *o)
{
 return(o->box != NULL ? o->box->place.h : o->ye - o->ya + 1);
}

static int e_get_opt_sw_spatial(int c, int x, int y, W_OPTSTR *o)
{
   int i, j, xmin, ymin, ret = 0;
   /* the widgets are looked for in the whole dialog, also where the screen cuts its frame */
   xmin = (c == CRI || c == CCRI) ? o->xa + e_opt_logical_width(o) - 1 : o->xa;
   ymin = (c == CUP || c == BUP) ? o->ya : o->ya + e_opt_logical_height(o) - 1;
   x -= o->xa;  xmin -= o->xa;
   y -= o->ya;  ymin -= o->ya;
   for(i = 0; i < o->wn; i++)
   {  if(e_get_sw_cmp(o->wstr[i]->xw, o->wstr[i]->yw, x, y,
         c ? xmin : o->wstr[i]->nw, ymin, c))
      {  xmin = o->wstr[i]->xw;  ymin = o->wstr[i]->yw;
         ret = o->wstr[i]->sw;
      }
   }
   for(i = 0; i < o->nn; i++)
   {  if(e_get_sw_cmp(o->nstr[i]->xw, o->nstr[i]->yw, x, y,
         c ? xmin : o->nstr[i]->nw, ymin, c))
      {  xmin = o->nstr[i]->xw;  ymin = o->nstr[i]->yw;
         ret = o->nstr[i]->sw;
      }
   }
   for(i = 0; i < o->sn; i++)
   {  if(e_get_sw_cmp(o->sstr[i]->x, o->sstr[i]->y, x, y,
         c ? xmin : e_opt_glyph_hit_width(o->sstr[i]->header), ymin, c))
      {  xmin = o->sstr[i]->x;  ymin = o->sstr[i]->y;
         ret = o->sstr[i]->sw;
      }
   }
   for(i = 0; i < o->pn; i++)
      for(j = 0; j < o->pstr[i]->np; j++)
      {  if(e_get_sw_cmp(o->pstr[i]->ps[j]->x, o->pstr[i]->ps[j]->y, x, y,
            c ? xmin : e_opt_glyph_hit_width(o->pstr[i]->ps[j]->header), ymin, c))
         {  xmin = o->pstr[i]->ps[j]->x;  ymin = o->pstr[i]->ps[j]->y;
            ret = o->pstr[i]->ps[j]->sw;
         }
      }
   for(i = 0; i < o->bn; i++)
   {  if(e_get_sw_cmp(o->bstr[i]->x, o->bstr[i]->y, x, y,
         c ? xmin : wpe_fit_cells(o->bstr[i]->header), ymin, c))
      {  xmin = o->bstr[i]->x;  ymin = o->bstr[i]->y;
         ret = o->bstr[i]->sw;
      }
   }
   return ret;
}

struct tab_entry { int y, x, sw, col; };

static int tab_entry_cmp(const void *a, const void *b)
{
 const struct tab_entry *ta = a, *tb = b;
 if (ta->col != tb->col) return ta->col - tb->col;
 if (ta->y != tb->y) return ta->y - tb->y;
 return ta->x - tb->x;
}

static int e_get_opt_sw_tab(int c, int x, int y, W_OPTSTR *o)
{
 struct tab_entry tabs[128];
 int n = 0, i, cur = -1, best = -1;
 int mid = (e_opt_logical_width(o) - 1) / 2 - o->vx;  /* the middle of the whole dialog, in the places the widgets have now */
 int two_col = 0, has_left = 0, has_right = 0;
 int btn_y = 0;

 x -= o->xa;
 y -= o->ya;
 for (i = 0; i < o->wn; i++)
 {
  tabs[n].x = o->wstr[i]->xw;
  tabs[n].y = o->wstr[i]->yw;
  tabs[n].sw = o->wstr[i]->sw;
  n++;
 }
 for (i = 0; i < o->nn; i++)
 {
  tabs[n].x = o->nstr[i]->xw;
  tabs[n].y = o->nstr[i]->yw;
  tabs[n].sw = o->nstr[i]->sw;
  n++;
 }
 for (i = 0; i < o->sn; i++)
 {
  tabs[n].x = o->sstr[i]->x;
  tabs[n].y = o->sstr[i]->y;
  tabs[n].sw = o->sstr[i]->sw;
  n++;
 }
 for (i = 0; i < o->pn; i++)
 {
  if (o->pstr[i]->np > 0)
  {
   tabs[n].x = o->pstr[i]->ps[0]->x;
   tabs[n].y = o->pstr[i]->ps[0]->y;
   tabs[n].sw = o->pstr[i]->ps[0]->sw;
   n++;
  }
 }
 for (i = 0; i < o->bn; i++)
 {
  tabs[n].x = o->bstr[i]->x;
  tabs[n].y = o->bstr[i]->y;
  tabs[n].sw = o->bstr[i]->sw;
  if (tabs[n].y > btn_y) btn_y = tabs[n].y;
  n++;
 }
 if (n == 0) return c;
 for (i = 0; i < n; i++)
 {
  if (tabs[i].y < btn_y)
  {
   if (tabs[i].x < mid) has_left = 1;
   else has_right = 1;
  }
 }
 two_col = has_left && has_right;
 for (i = 0; i < n; i++)
 {
  if (tabs[i].y >= btn_y)
   tabs[i].col = 2;
  else if (two_col && tabs[i].x >= mid)
   tabs[i].col = 1;
  else
   tabs[i].col = 0;
 }
 qsort(tabs, n, sizeof(struct tab_entry), tab_entry_cmp);
 for (i = 0; i < n; i++)
  if (tabs[i].y == y && tabs[i].x == x) { cur = i; break; }
 if (cur < 0)
 {
  int dist, best_dist = 9999;
  for (i = 0; i < n; i++)
  {
   dist = (tabs[i].y - y) * 100 + (tabs[i].x - x);
   if (dist < 0) dist = -dist;
   if (dist < best_dist) { best_dist = dist; cur = i; }
  }
 }
 if (cur < 0) cur = 0;
 if (c == WPE_TAB)
  best = (cur + 1) % n;
 else
  best = (cur - 1 + n) % n;
 return tabs[best].sw;
}

int e_get_opt_sw(int c, int x, int y, W_OPTSTR *o)
{
   int ret;
   if( c != 0 && c != CUP && c != CDO && c != CLE && c != CRI && c != BUP &&
       c != BDO && c != CCLE && c != CCRI && c != WPE_TAB && c != WPE_BTAB )
	return(c);
   if (c == WPE_TAB || c == WPE_BTAB)
    return e_get_opt_sw_tab(c, x, y, o);
   ret = e_get_opt_sw_spatial(c, x, y, o);
   return(!ret ? c : ret);
}

/**
 * e_opt_box_refresh - Tell the layout owner which window the dialog sits on.
 * @box: the dialog's box.
 *
 * Called before every placement, so the dialog is centred on the window that
 * is under it now, after the windows were laid out for a new screen size.  A
 * tool or output pane is a small docked strip; a dialog centred on it lands
 * squashed in a corner (and, when it is the pane the user just used,
 * unusable), so the owner centres such dialogs on the whole screen.
 */
static void e_opt_box_refresh(WpeBox *box)
{
   W_OPTSTR *o = box->self;
   FENSTER *ef = o->f->ed->f[o->f->ed->mxedt];

   /* A dialog that can build its words and buttons again does so before the owner places it, for the
      screen as it is now, so the frame it is given and the box's fit are those of the new size. */
   if (o->reflow != NULL && (o->laid_cols != MAXSCOL || o->laid_rows != MAXSLNS ||
                             o->laid_cut != wpe_grid_is_cut()))
   {
      o->reflow(o, o->reflow_ud);
      o->laid_cols = MAXSCOL;
      o->laid_rows = MAXSLNS;
      o->laid_cut = wpe_grid_is_cut();
      box->place.w = o->xe - o->xa + 1;
      box->place.h = o->ye - o->ya + 1;
      o->reflowed = 1;
   }

   wpe_box_within(&box->place, ef->a.x, ef->a.y, ef->e.x, ef->e.y,
                  e_window_is_dock_pane(ef));
}

/* The text drawer's "no hot key": a plain text row of a dialog lights none. */
#define E_OPT_NO_HOT (-1)

static int e_opt_btn_top(const W_OPTSTR *o);
static int e_opt_words_in_view(const W_OPTSTR *o);

/* The rows of words one step of the mouse wheel moves. */
#define E_OPT_WHEEL_ROWS 3

/**
 * e_opt_element_visible - Decide whether a widget may be drawn in the frame.
 * @o:     the dialog
 * @ex:    the widget's first column, relative to the frame's left border
 * @ey:    the widget's row, relative to the frame's top border
 * @width: the cells the widget paints from @ex to the right
 *
 * When the screen is too small the dialog is clamped into the top-left corner
 * and its frame shrinks, but the user must still see a clean border rather
 * than labels and fields running through it.  A widget is drawn only when its
 * whole extent lies strictly inside the frame (the border rows and columns
 * excluded); one that would cross the right border is left out entirely, just
 * like one whose row falls below the bottom border.  All-or-nothing is the
 * honest choice: a text field cut mid-way would show a truncated value with no
 * hint that it is truncated.
 */
static int e_opt_element_visible(W_OPTSTR *o, int ex, int ey, int width)
{
 int ax = o->xa + ex;
 int ay = o->ya + ey;
 int last = ax + width - 1;
 /* a text clears the cell before it and the one behind it: in a cut frame that
    must not be the border */
 int margin = (o->box != NULL && !o->box->fits) ? 1 : 0;
 return (ay > o->ya && ay < o->ye && ax - margin > o->xa && last + margin < o->xe);
}

/**
 * e_opt_field_visible - Visibility of a labelled field (text or numeric).
 *
 * The label and the entry box are drawn at separate cells; the user sees the
 * field as one thing, so it is drawn only when both parts fit.  A label on a
 * row of its own above the entry may be cut (e_opt_label_put): its length is
 * no reason to hide the entry.
 */
static int e_opt_field_visible(W_OPTSTR *o, int xt, int yt, const char *header,
                               int xw, int yw, int nw)
{
 int label_cells = (yt == yw) ? wpe_fit_cells(header) : 1;

 if (!e_opt_element_visible(o, xt, yt, label_cells))
  return 0;
 return e_opt_element_visible(o, xw, yw, nw);
}

/* The most cells of a line of words a cut form shows. */
#define E_OPT_WORDS_CUT_CELLS 200

/**
 * e_opt_cut_to_frame - The start of a text that is wider than the frame of the dialog.
 * @o: the dialog; @x: the text's column in the frame, inside it; @text: the text.
 * @out: receives what fits, "..." where the text goes on.
 */
static void e_opt_cut_to_frame(const W_OPTSTR *o, int x, const char *text,
                               char out[WPE_FIT_SIZE(E_OPT_WORDS_CUT_CELLS)])
{
 int room = o->xe - o->xa - x - 2;      /* less the cell a text clears behind it */

 if (room > E_OPT_WORDS_CUT_CELLS)
  room = E_OPT_WORDS_CUT_CELLS;
 if (room < 1)
  room = 1;
 wpe_fit_start(out, WPE_FIT_SIZE(E_OPT_WORDS_CUT_CELLS), text, room);
}

/**
 * e_opt_label_put - Paint the label of a field the frame holds.
 * @xt, @yt: its place in the frame; @header: the label; @nc: its underlined letter.
 *
 * What the user gets: a screen made narrower under a dialog still shows what
 * the field is for, "..." where the label goes on.
 */
static void e_opt_label_put(W_OPTSTR *o, int xt, int yt, const char *header, int nc)
{
 char fitted[WPE_FIT_SIZE(E_OPT_WORDS_CUT_CELLS)];

 if (!e_opt_element_visible(o, xt, yt, wpe_fit_cells(header)))
 {
  e_opt_cut_to_frame(o, xt, header, fitted);
  header = fitted;
 }
 e_pr_str(o->xa + xt, o->ya + yt, header, o->ftt, nc, 1, o->fts, 0);
}

/**
 * e_opt_draw_text_field - Paint a text field's current value in its box.
 *
 * Used at the first layout and again after the user has left the field, so
 * what is shown is always the value the dialog holds.  A field with a
 * drop-down history (@df) draws its arrow with the value.
 */
static void e_opt_draw_text_field(W_OPTSTR *o, int i)
{
 W_O_WRSTR *w = o->wstr[i];
 int x = o->xa + w->xw;
 int y = o->ya + w->yw;

 if (!w->df)
  e_schr_nchar(w->txt, x, y, 0, w->nw, o->fwt);
 else
  e_schr_nchar_wsv(w->txt, x, y, 0, w->nw, o->fwt, o->fws);
}

/* The two looks of a check/radio label and of a button face. */
#define OPT_LOOK_PLAIN   0
#define OPT_LOOK_FOCUSED 1

/**
 * e_opt_draw_checkbox_label - Paint a checkbox's label plain or highlighted.
 *
 * The highlight is the user's only sign of which checkbox will react to
 * Space; it goes on when the box takes the focus and off when it loses it.
 */
static void e_opt_draw_checkbox_label(W_OPTSTR *o, int i, int look)
{
 W_O_SSWSTR *s = o->sstr[i];
 int x = o->xa + s->x + OPT_GLYPH_WIDTH;
 int y = o->ya + s->y;

 if (look == OPT_LOOK_FOCUSED)
  e_pr_str(x, y, s->header, o->fsa, s->nc, 1, o->fsa, 0);
 else
  e_pr_str(x, y, s->header, o->fst, s->nc, 1, o->fss, 0);
}

/**
 * e_opt_draw_radio_label - Paint one radio option's label plain or highlighted.
 */
static void e_opt_draw_radio_label(W_OPTSTR *o, int i, int j, int look)
{
 W_O_SPSWSTR *p = o->pstr[i]->ps[j];
 int x = o->xa + p->x + OPT_GLYPH_WIDTH;
 int y = o->ya + p->y;

 if (look == OPT_LOOK_FOCUSED)
  e_pr_str(x, y, p->header, o->fsa, p->nc, 1, o->fsa, 0);
 else
  e_pr_str(x, y, p->header, o->fst, p->nc, 1, o->fss, 0);
}

/**
 * e_opt_draw_button - Paint a button face plain or in its focused colours.
 */
static void e_opt_draw_button(W_OPTSTR *o, int i, int look)
{
 W_O_BTTSTR *b = o->bstr[i];
 int x = o->xa + b->x;
 int y = o->ya + b->y;

 if (look == OPT_LOOK_FOCUSED)
  e_pr_str(x, y, b->header, o->fbz, b->nc, -1, o->fbz, o->ftt);
 else
  e_pr_str(x, y, b->header, o->fbt, b->nc, -1, o->fbs, o->ftt);
}

/**
 * e_opt_draw_words_cut - Paint the start of a line of words wider than a cut form.
 * @o: the dialog; @t: the line.
 *
 * What the user gets: on a narrow screen a form still says what its field is
 * for, "..." where the line goes on.  A question's words are never cut here:
 * its yes waits until each of them was in view.
 */
static void e_opt_draw_words_cut(W_OPTSTR *o, const W_O_TXTSTR *t)
{
 char fitted[WPE_FIT_SIZE(E_OPT_WORDS_CUT_CELLS)];

 if (o->ask != NULL || !e_opt_element_visible(o, t->x, t->y, 1))
  return;
 e_opt_cut_to_frame(o, t->x, t->txt, fitted);
 e_pr_text(o->xa + t->x, o->ya + t->y, fitted, o->ftt, 0, E_OPT_NO_HOT, o->ftt);
}

/** e_opt_draw_words - Paint the lines of words that stand in the frame. */
static void e_opt_draw_words(W_OPTSTR *o)
{
 int i;

 for (i = 0; i < o->tn; i++)
 {
  W_O_TXTSTR *t = o->tstr[i];
  t->owed = 0;
  if (!e_opt_element_visible(o, t->x, t->y, wpe_fit_cells(t->txt)))
  {
   e_opt_draw_words_cut(o, t);
   continue;
  }
  if (o->words_only && o->pin_y > 0 && t->y >= e_opt_btn_top(o) - 1)
   continue;                 /* the words end above the pinned buttons */
  e_pr_text(o->xa + t->x, o->ya + t->y, t->txt, o->ftt, 0, E_OPT_NO_HOT, o->ftt);
  if (i < E_OPT_SEEN_MAX)
   o->words_viewed[i] = 1;
 }
}

/**
 * e_opt_draw_widgets - Lay out every widget of a freshly framed dialog.
 *
 * Runs at the first layout and after every from-scratch redraw (a terminal
 * resize, a picker that floated over the box).  Each widget is drawn only when
 * it fits inside the frame, so a dialog clipped by a small screen keeps a
 * clean border.
 */
static void e_opt_draw_widgets(W_OPTSTR *o)
{
 int i, j;

 e_opt_draw_words(o);
 for (i = 0; i < o->wn; i++)
 {
  W_O_WRSTR *w = o->wstr[i];
  if (!e_opt_field_visible(o, w->xt, w->yt, w->header, w->xw, w->yw, w->nw))
   continue;
  e_opt_label_put(o, w->xt, w->yt, w->header, w->nc);
  e_opt_draw_text_field(o, i);
 }
 for (i = 0; i < o->nn; i++)
 {
  W_O_NUMSTR *n = o->nstr[i];
  if (!e_opt_field_visible(o, n->xt, n->yt, n->header, n->xw, n->yw, n->nw))
   continue;
  e_opt_label_put(o, n->xt, n->yt, n->header, n->nc);
  e_schr_nzif(n->num, o->xa + n->xw, o->ya + n->yw, n->nw, o->fwt);
 }
 for (i = 0; i < o->sn; i++)
 {
  W_O_SSWSTR *s = o->sstr[i];
  if (!e_opt_element_visible(o, s->x, s->y, e_opt_glyph_hit_width(s->header)))
   continue;
  e_opt_draw_checkbox_label(o, i, OPT_LOOK_PLAIN);
  e_pr_str(o->xa + s->x, o->ya + s->y, "[ ]", o->fst, -1, 1, 0, 0);
  if (s->num)
   e_pr_char(o->xa + s->x + 1, o->ya + s->y, 'X', o->fst);
 }
 for (i = 0; i < o->pn; i++)
 {
  for (j = 0; j < o->pstr[i]->np; j++)
  {
   W_O_SPSWSTR *p = o->pstr[i]->ps[j];
   if (!e_opt_element_visible(o, p->x, p->y, e_opt_glyph_hit_width(p->header)))
    continue;
   e_pr_str(o->xa + p->x, o->ya + p->y, "( ) ", o->fst, -1, 1, 0, 0);
   e_opt_draw_radio_label(o, i, j, OPT_LOOK_PLAIN);
   e_pr_str(o->xa + p->x, o->ya + p->y, "( )", o->fst, -1, 1, 0, 0);
   if (o->pstr[i]->num == j)
    e_pr_char(o->xa + p->x + 1, o->ya + p->y, '*', o->fst);
  }
 }
 for (i = 0; i < o->bn; i++)
 {
  W_O_BTTSTR *b = o->bstr[i];
  if (!e_opt_element_visible(o, b->x, b->y, wpe_fit_cells(b->header)))
   continue;
  e_opt_draw_button(o, i, OPT_LOOK_PLAIN);
 }
}

/**
 * e_opt_text_show - Put a changed line of words on the screen in place of the old ones.
 * @o: the dialog, with no box over it; @t: the line.
 */
static void e_opt_text_show(W_OPTSTR *o, W_O_TXTSTR *t)
{
 int i;

 if (e_opt_element_visible(o, t->x, t->y, t->old_cells))
  for (i = 0; i < t->old_cells; i++)
   e_pr_char(o->xa + t->x + i, o->ya + t->y, ' ', o->ftt);
 if (e_opt_element_visible(o, t->x, t->y, wpe_fit_cells(t->txt)))
  e_pr_text(o->xa + t->x, o->ya + t->y, t->txt, o->ftt, 0, E_OPT_NO_HOT, o->ftt);
 t->owed = 0;
 e_refresh();
}

/** e_opt_box_uncovered - The box over the dialog has gone: show the lines that changed under it. */
static void e_opt_box_uncovered(WpeBox *box)
{
 W_OPTSTR *o = box->self;
 int i;

 for (i = 0; i < o->tn; i++)
  if (o->tstr[i]->owed)
   e_opt_text_show(o, o->tstr[i]);
}

/**
 * e_opt_text_set - Write a new text on a line of words the dialog shows.
 * @o: the dialog, open; @index: the line's number among the words added with e_add_txtstr;
 * @text: the new words.
 * Return: 0 when the line has the new words, -1 when there is no such line or no memory.
 *
 * What the user gets: a line of a dialog that was "checking ..." says what it found when
 * the answer comes, while the dialog is up and whatever he is doing in it; the old words
 * are cleared first, so a shorter text leaves nothing of the longer one.  A list or a
 * message over the dialog stays whole: the line changes on the screen when it has gone.
 */
int e_opt_text_set(W_OPTSTR *o, int index, const char *text)
{
 W_O_TXTSTR *t;
 char *copy;

 if (!o || index < 0 || index >= o->tn)
  return -1;
 t = o->tstr[index];
 copy = WpeStrdup(text);
 if (!copy)
  return -1;
 if (!t->owed)
  t->old_cells = wpe_fit_cells(t->txt);
 FREE(t->txt);
 t->txt = copy;
 t->owed = 1;
 if (o->box != NULL && wpe_box_on_top(o->box))
  e_opt_text_show(o, t);
 return 0;
}

/**
 * e_opt_draw_marks - Refresh every [X] and (*) mark from the dialog's values.
 *
 * Drawn as Borland-style text glyphs in EVERY mode.  The former NEWSTYLE+X11
 * branch drew a 3D bevel via e_make_xrect_abs whose checked and unchecked
 * states differ only by a subtle highlight bit -- invisible to the user, so
 * toggling a box in xwpe looked like nothing happened (the value DID flip).
 * The 'X' / '*' glyphs match the first layout and the ncurses path, and
 * render clearly under Xft.
 */
static void e_opt_draw_marks(W_OPTSTR *o)
{
 int i, j;

 for (i = 0; i < o->sn; i++)
 {
  W_O_SSWSTR *s = o->sstr[i];
  if (!e_opt_element_visible(o, s->x, s->y, e_opt_glyph_hit_width(s->header)))
   continue;          /* the box is cut there: no widget, so no mark */
  if (s->num)
   e_pr_char(o->xa + s->x + 1, o->ya + s->y, 'X', o->fst);
  else
   e_pr_char(o->xa + s->x + 1, o->ya + s->y, ' ', o->fst);
 }
 for (i = 0; i < o->pn; i++)
 {
  for (j = 0; j < o->pstr[i]->np; j++)
  {
   W_O_SPSWSTR *p = o->pstr[i]->ps[j];
   if (!e_opt_element_visible(o, p->x, p->y, e_opt_glyph_hit_width(p->header)))
    continue;         /* the box is cut there: no widget, so no mark */
   if (o->pstr[i]->num == j)
    e_pr_char(o->xa + p->x + 1, o->ya + p->y, '*', o->fst);
   else
    e_pr_char(o->xa + p->x + 1, o->ya + p->y, ' ', o->fst);
  }
 }
}

/* What the loop does with the widget code it carries: give that widget the
   focus (highlight it and wait for a key) or activate it (toggle the checkbox,
   select the radio, press the button).  A mouse click or an accelerator letter
   asks for activation; everything else -- a focus move, Space on a toggle, an
   unknown key, leaving the move mode, a redraw after a resize -- asks for the
   focus only.  Keeping the two apart is what stops a mere refocus from
   flipping the checkbox that happens to be under the focus. */
#define OPT_ACTIVATE 0
#define OPT_FOCUS    1

/* Answer of a button run: go on with the loop, or redraw the box in place. */
#define OPT_CONTINUE 0
#define OPT_RESTART  1

/* The input state the dialog loop carries from one key to the next. */
struct opt_run {
 int c;      /* the key or widget code to dispatch next */
 int cold;   /* the widget that had the focus last */
 int sw;     /* OPT_FOCUS or OPT_ACTIVATE, the meaning of c */
 int ret;    /* the dialog's result: 0 applies, WPE_ESC cancels, else a button's code */
};

/**
 * e_opt_refocus - Give the focus back to the widget that had it.
 *
 * Used after anything that is neither a click nor an accelerator: an unknown
 * key, Space on a toggle, leaving the keyboard move mode, a button action
 * that kept the dialog open.  The widget is highlighted again and waits for
 * the next key; it is never activated, so moving the box or pressing a key
 * the dialog does not know cannot flip the checkbox under the focus.
 */
static void e_opt_refocus(struct opt_run *r)
{
 r->c = r->cold;
 r->sw = OPT_FOCUS;
}

/**
 * e_opt_cancel - End the dialog without applying anything.
 *
 * Esc from whatever widget has the focus, and the drawn close box (which the
 * mouse layer reports as Esc), both mean "forget it": the loop ends and the
 * caller sees WPE_ESC, so nothing is applied or saved.  One Esc is enough
 * from a checkbox or a radio as much as from a text field or a button; the
 * widget itself has no say in it.
 */
static void e_opt_cancel(struct opt_run *r)
{
 r->c = WPE_ESC;
 r->sw = OPT_ACTIVATE;
 r->ret = WPE_ESC;
}

/**
 * e_opt_submit_default - Enter on a non-button widget presses the default button.
 *
 * The Borland convention: Enter anywhere in the dialog is Ok.  The default
 * button's code is dispatched for activation, so its action runs (or the
 * dialog returns its code) exactly as if it had been clicked.
 */
static void e_opt_submit_default(W_OPTSTR *o, struct opt_run *r)
{
 r->c = o->crsw;
 r->sw = OPT_ACTIVATE;
}

/**
 * e_opt_press_button - Enter on a focused button presses that very button.
 *
 * A Cancel button carries the cancel key itself as its code, so pressing it
 * is the same as Esc: the dialog ends with nothing applied.  Any other button
 * is dispatched for activation, as a click on it would be.
 */
static void e_opt_press_button(W_OPTSTR *o, struct opt_run *r, int i)
{
 if (o->bstr[i]->sw == WPE_ESC)
 {
  e_opt_cancel(r);
  return;
 }
 r->c = o->bstr[i]->sw;
 r->sw = OPT_ACTIVATE;
}

/**
 * e_opt_focus_by_key - Turn a navigation key into the widget it leads to.
 * @x, @y: screen cell of the widget that has the focus now
 *
 * Tab, Shift-Tab and the arrows move the focus: the key is replaced by the
 * code of the widget they lead to, for focusing.  Any other key is kept as it
 * is, for activation: the loop then matches it against the accelerators (a
 * letter presses the widget whose hot letter it is) and, when nothing
 * matches, the focus simply returns to where it was.
 */
static int e_opt_turns_page(W_OPTSTR *o, int c);

static void e_opt_focus_by_key(W_OPTSTR *o, struct opt_run *r, int x, int y)
{
 int key = r->c;

 if (!e_opt_turns_page(o, key))          /* a page's own key is no move of the focus */
  r->c = e_get_opt_sw(key, x, y, o);
 if (r->c != key)
  r->sw = OPT_FOCUS;
 else
  r->sw = OPT_ACTIVATE;
}

/* The words of a question that dropped a key, in the row above its buttons;
   the way out comes first. */
#define E_OPT_WAIT_WORDS "Wait a second, then press it again"
/* The most the line that says where his text goes may be. */
#define E_OPT_TEXT_WORDS_MAX 160
/* The most cells of the box's row that says how it is answered. */
#define E_OPT_ROW_CELLS      200
/* When the store of kept keys has less room than this, the box says that what
   he types is lost from now on (a paste fills it in a moment). */
#define E_OPT_ROOM_WARN      4096
/* ... and for a box too narrow for it (40 columns). */
#define E_OPT_WAIT_SHORT "Wait a second, press again"
/* ... and for a key he still holds from before it opened. */
#define E_OPT_HELD_WORDS "Let go of the key first"

static int e_opt_find_text_field(W_OPTSTR *o, int c);
static int e_opt_find_num_field(W_OPTSTR *o, int c);
static int e_opt_find_checkbox(W_OPTSTR *o, int c);
static int e_opt_find_radio(W_OPTSTR *o, int c, int *group, int *option);
static int e_opt_find_button(W_OPTSTR *o, int c);
static int e_opt_ask_scrolls(const W_OPTSTR *o);
static int e_opt_unseen(const W_OPTSTR *o);
static int e_opt_scroll_text(W_OPTSTR *o, WpeBox *box, int dy);

/**
 * e_opt_turns_page - Does this key turn a page of this dialog?
 * @o: the dialog; @c: what the reader returned.
 *
 * What the user gets: a question read in pages is paged at the pace he reads
 * it: PgDn and PgUp answer nothing, so they wait for no silence.
 */
static int e_opt_turns_page(W_OPTSTR *o, int c)
{
 return (c == BDO || c == BUP) && e_opt_find_button(o, c) >= 0;
}

/**
 * e_opt_say - Tell a user whose key was dropped how to go on.
 * @o: the question; @words: what to say, in the row it keeps for it.
 *
 * What the user gets: one short line, shown only when a key was dropped (it
 * came too soon, or it is a key he still holds), whose first words are the
 * way out.  A box too narrow for the whole line gets the short one.
 */
static void e_opt_say(W_OPTSTR *o, const char *words)
{
 char fitted[WPE_FIT_SIZE(E_OPT_ROW_CELLS)];
 char row[WPE_FIT_SIZE(E_OPT_ROW_CELLS) + E_OPT_ROW_CELLS];
 int inner = o->xe - o->xa - 3;   /* the cells between the frames, less the blank
                                     e_pr_text clears on each side of its text */
 WpeFit fit;
 int left;

 if (inner < 1)
  return;
 if (inner > E_OPT_ROW_CELLS)
  inner = E_OPT_ROW_CELLS;
 if (wpe_fit_cells(words) > inner && strcmp(words, E_OPT_WAIT_WORDS) == 0)
  words = E_OPT_WAIT_SHORT;
 fit = wpe_fit_start(fitted, sizeof fitted, words, inner);   /* a narrow box shows what fits, whole letters */
 left = (inner - fit.cells) / 2;
 WPE_FMT_SHOWN(row, "%*s%s%*s", left, "", fitted, inner - fit.cells - left, "");
 e_pr_text(o->xa + 2, o->ya + o->guard_row, row, o->ftt, 0, E_OPT_NO_HOT, o->ftt);
 e_refresh();
}

/* What a cut question says when an answer that costs comes before the words were all in view. */
#define E_OPT_UNSEEN_WORDS "Read on first: PgDn shows more"
/* ... and when the screen has no row for even one row of its words. */
#define E_OPT_TOO_SMALL_FMT "Needs a screen of %d x %d; this one is %d x %d"
/* The same two in a box too narrow for them: the key and the size are never what is cut. */
#define E_OPT_UNSEEN_SHORT "PgDn shows more first"
#define E_OPT_TOO_SMALL_SHORT_FMT "Needs a screen of %d x %d"

/**
 * e_opt_least_rows - The rows of screen a cut question needs to show one row of its words and its buttons.
 * @o: the question, its buttons pinned.
 * Return: the rows, counting the menu bar and the status row.
 */
static int e_opt_least_rows(const W_OPTSTR *o)
{
 int i, last = 0;

 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->y > last)
   last = o->bstr[i]->y;
 for (i = 0; i < o->sn; i++)
  if (o->sstr[i]->y > last)
   last = o->sstr[i]->y;
 return(last - e_opt_btn_top(o) + 1 + 5 + 2);    /* the buttons, the frame with a row of words between blanks, bar and status */
}

/**
 * e_opt_refuse_unseen - Do not take a yes to words that were not all in view.
 * @o: the question; @r: the loop's state; @i: the button he pressed.
 *
 * What the user gets: nothing is said yes to that he has not seen.  The line in the last row of the box
 * says why and which key shows the rest, and the focus stays on the button.
 */
static void e_opt_refuse_unseen(W_OPTSTR *o, struct opt_run *r, int i)
{
 char fitted[WPE_FIT_SIZE(E_OPT_ROW_CELLS)];
 char small[E_OPT_ROW_CELLS];
 const char *words = E_OPT_UNSEEN_WORDS;
 int inner = o->xe - o->xa - 3;
 WpeFit fit;

 wpe_ui_trace("answer refused: part of the question has not been in view");
 r->c = o->bstr[i]->sw;
 r->sw = OPT_FOCUS;
 if (e_opt_words_in_view(o) < 1)       /* no row of the words fits: the words cannot be scrolled in */
 {
  WPE_FMT_SHOWN(small, E_OPT_TOO_SMALL_FMT, o->box->place.w, e_opt_least_rows(o), MAXSCOL, MAXSLNS);
  if (wpe_fit_cells(small) > inner)
   WPE_FMT_SHOWN(small, E_OPT_TOO_SMALL_SHORT_FMT, o->box->place.w, e_opt_least_rows(o));
  words = small;
 }
 else if (wpe_fit_cells(words) > inner)
  words = E_OPT_UNSEEN_SHORT;
 if (inner < 1)
  return;
 if (inner > E_OPT_ROW_CELLS)
  inner = E_OPT_ROW_CELLS;
 fit = wpe_fit_start(fitted, sizeof fitted, words, inner);
 e_pr_text(o->xa + 2, o->ye - 1, fitted, o->ftt, inner > fit.cells ? inner : 0, E_OPT_NO_HOT, o->ftt);
 e_refresh();
}

/**
 * e_opt_text_words - How a question that takes no plain key is answered.
 * @o: the question; @words, @size: receive "Alt-R runs it, Esc closes this",
 * and once he has typed text under it "Your text goes to a.scala. Alt-R runs
 * it, Esc closes this".
 *
 * The file is the window he saw under the box; the letter is the one of the
 * first button when that button is not Cancel.
 */
static void e_opt_text_words(const W_OPTSTR *o, char *words, size_t size)
{
 const W_O_BTTSTR *run = o->bn > 0 ? o->bstr[0] : NULL;
 int has_run = run && strcmp(run->header, "Cancel") != 0 && run->nc >= 0;
 int letter = has_run ? toupper((unsigned char)run->header[run->nc]) : 0;
 const char *does = (has_run && strcmp(run->header, "Use mine") == 0) ? "uses yours" : "runs it";
 char how[E_OPT_TEXT_WORDS_MAX];

 if (letter)
  WPE_FMT_SHOWN(how, "Alt-%c %s, Esc closes this", letter, does);
 else
  WPE_FMT_SHOWN(how, "Esc closes this");
 if (o->text_full)
  wpe_fmt_shown(words, size, "Nearly full: soon no more of your text is kept. %s", how);
 else if (o->text_typed)
  wpe_fmt_shown(words, size, "Your text goes to %s. %s", o->text_file, how);
 else
  wpe_fmt_shown(words, size, "%s", how);
}

/**
 * e_opt_say_how - Say in the box's row how it is answered, and where his text goes.
 * @o: the question.
 */
static void e_opt_say_how(const W_OPTSTR *o)
{
 char words[E_OPT_TEXT_WORDS_MAX];

 e_opt_text_words(o, words, sizeof words);
 e_opt_say((W_OPTSTR *)o, words);
}

/**
 * e_opt_keeps_text - Keep a key of his text under the box, and say where it goes.
 * @o: the question; @c: the key.
 */
static void e_opt_keeps_text(W_OPTSTR *o, int c)
{
 int was_typed = o->text_typed, was_full = o->text_full;

 wpe_paint_question_keep(c);
 o->text_typed = 1;
 if (wpe_paint_keys_room() < E_OPT_ROOM_WARN)
  o->text_full = 1;
 if (!was_typed || o->text_full != was_full)
  e_opt_say_how(o);                /* the row is drawn when it changes, not for each key of a paste */
}

/**
 * e_opt_keeps_typing - Is every key typed under this question kept for the user's window?
 * @o: the question.
 *
 * What the user gets: a question that opened by itself while he typed takes nothing from him.  His
 * letters, his Backspace and his commands wait in their order and reach his file when the box is gone;
 * only Alt with the letter of a button, a click and Esc answer, at any pace.
 * Return: 1 for such a question, else 0.
 */
static int e_opt_keeps_typing(const W_OPTSTR *o)
{
 return(o->guarded && o->letters_off);
}

/** e_opt_key_moves - Does this key move in a box: an arrow, Tab, a page, an end, the wheel? */
static int e_opt_key_moves(int c)
{
 return(c == CUP || c == CDO || c == CLE || c == CRI || c == BUP || c == BDO || c == POS1 || c == ENDE ||
        c == WPE_TAB || c == WPE_BTAB || c == WPE_SCROLL_UP || c == WPE_SCROLL_DOWN);
}

/**
 * e_opt_names_a_choice - Is this the letter of a check box, a radio button or a field of the box?
 *
 * What the user gets: E ticks "Empty the wastebasket" and the Q right behind
 * it is taken, as in any dialog: the letter was said to this box.
 */
static int e_opt_names_a_choice(W_OPTSTR *o, int c)
{
 int group, option;

 return(e_opt_find_checkbox(o, c) >= 0 || e_opt_find_radio(o, c, &group, &option) ||
        e_opt_find_text_field(o, c) >= 0 || e_opt_find_num_field(o, c) >= 0);
}

/**
 * e_opt_net_key - What is this key to the box (we_askkey.h)?
 * @o: the box; @c: what the reader returned.
 *
 * What the user gets: Alt with the letter of a button and a click are said to
 * the box; Alt-F or Ctrl-Q are not, and a letter that comes with one is no
 * answer.  A dialog he moves and types in, which asks nothing, only takes a
 * prefix and its letter together.
 */
static WpeNetKey e_opt_net_key(W_OPTSTR *o, int c)
{
 int alt = wpe_key_is_alt_letter(c), mine = c > 0 && e_opt_find_button(o, c) >= 0;

 if (c == 0 || c == WPE_RESIZE || c == WPE_TOP_CHANGED)
  return(WPE_NET_KEY_RESIZE);
 if (c == WPE_ESC)
  return(WPE_NET_KEY_CLOSE);
 if (e_opt_turns_page(o, c))
  return(WPE_NET_KEY_PAGE);
 if (c < 0 || (alt && (mine || e_opt_names_a_choice(o, c))))
  return(WPE_NET_KEY_NAMED);
 if (!mine && wpe_binding_prefix(c, wpe_binding_style(o->f->ed->edopt)) != WPE_ACT_NONE)
  return(WPE_NET_KEY_PREFIX);
 if (o->ask == NULL && !o->guarded)
  return(WPE_NET_KEY_OTHER);
 if (c == WPE_CR)
  return(WPE_NET_KEY_ENTER);
 if (e_opt_key_moves(c))
  return(WPE_NET_KEY_MOVE);
 if (alt || c < ' ')
  return(WPE_NET_KEY_FOREIGN);
 if (mine || c == ' ' || e_opt_names_a_choice(o, c))
  return(WPE_NET_KEY_YES);             /* each letter of a button: what a No costs is the box's to know */
 return(wpe_code_is_text(c) ? WPE_NET_KEY_TEXT : WPE_NET_KEY_OTHER);
}

/**
 * e_opt_net_facts - What is so as this key comes.
 *
 * A box one of his keys opened is his; one the program opened is awake and has
 * its second, or sleeps while he types for his window.  It never falls asleep
 * at a letter it does not know: he has no key that would wake it.
 */
static WpeNetKeyFacts e_opt_net_facts(W_OPTSTR *o, WpeNetKey key, int c)
{
 WpeNetKeyFacts q;
 int at = key == WPE_NET_KEY_YES ? e_opt_find_button(o, c) : -1;

 memset(&q, 0, sizeof q);
 q.state = e_opt_keeps_typing(o) ? WPE_NET_ASLEEP : o->guarded || o->not_at_once ? WPE_NET_AWAKE : WPE_NET_OWN;
 q.prefix = o->prefix_waits != 0;
 q.quiet = wpe_paint_key_after_silence();
 q.his = q.moved = q.enter_answers = 1;
 q.whole = !(at >= 0 && o->bstr[at]->costs && e_opt_ask_scrolls(o) && e_opt_unseen(o));  /* the button refuses it and names PgDn */
 q.keeps_text = e_opt_keeps_typing(o);
 q.typing = o->after_foreign;
 q.held = key != WPE_NET_KEY_CLOSE && key != WPE_NET_KEY_NAMED && key != WPE_NET_KEY_PAGE && key != WPE_NET_KEY_RESIZE && !q.prefix &&
          !o->guarded && o->ask != NULL && !o->ask->series && wpe_paint_held_key(c);
 return(q);
}

/**
 * e_opt_net_take - Judge one key at the box and do what it came to.
 * @o: the box; @c: the key.
 *
 * What the user gets: the same key says the same at every question (we_askkey.h).
 * Return: 1 when the key goes on to the box's widgets, 0 when it is used up.
 */
static int e_opt_net_take(W_OPTSTR *o, int c)
{
 WpeNetKey key = e_opt_net_key(o, c);
 int first = c < 0 ? (o->prefix_waits = 0) : o->prefix_waits;       /* a click ends a prefix */
 WpeNetKeyFacts q = e_opt_net_facts(o, key, c);
 WpeNetStep step = wpe_net_step(&q, key, 0);

 o->prefix_waits = !step.prefix ? 0 : first ? first : c;
 o->not_at_once = q.state == WPE_NET_OWN ? step.state == WPE_NET_AWAKE : o->not_at_once && !q.quiet;
 if (key == WPE_NET_KEY_FOREIGN && !q.prefix)
  o->after_foreign = 1;
 else if (q.quiet || step.act == WPE_NET_MOVES)
  o->after_foreign = 0;                  /* he moves in the box: the Alt letter behind that is said to it */
 switch (step.act)
 {
  case WPE_NET_PREFIX_ON:
   return(0);
  case WPE_NET_HIS_TEXT:
   e_opt_keeps_text(o, c);
   return(0);
  case WPE_NET_ELSEWHERE:
  case WPE_NET_PREFIX_BACK:
   if (q.keeps_text)
   {
    e_opt_keeps_text(o, first);          /* both halves are his command, and wait for his window */
    e_opt_keeps_text(o, c);
   }
   else if (o->guarded)
    e_opt_say(o, E_OPT_WAIT_WORDS);
   return(0);
  case WPE_NET_LET_GO:
   e_opt_say(o, E_OPT_HELD_WORDS);
   return(0);
  case WPE_NET_WAITS:
   e_opt_say(o, E_OPT_WAIT_WORDS);       /* a plain key came too soon: it costs only the wait */
   return(0);
  case WPE_NET_NAMES_KEYS:
   if (!o->guarded)
    return(1);                           /* the box's own line and buttons say its keys */
   e_opt_say(o, E_OPT_WAIT_WORDS);
   return(0);
  default:
   return(1);
 }
}

/**
 * e_opt_read_key - Wait for the focused widget's next key or mouse action.
 *
 * A mouse report is resolved by the mouse layer into the code of the widget
 * under the pointer (to be activated, like an accelerator), into Esc for the
 * close box, or into -1 for a click that means nothing in this dialog.
 */
static int e_opt_read_key(W_OPTSTR *o)
{
 int c;

 do
  c = e_opt_getch(o);
 while (!e_opt_net_take(o, c));
#if MOUSE
 if (c < 0)
  c = e_opt_mouse(o, c);
#endif
 return c;
}

/**
 * e_opt_code_matches - Does key or widget code @c name this widget?
 *
 * A widget is addressed either by its own code (the focus mover and the mouse
 * layer produce those) or by its accelerator letter, typed plain or with Alt.
 */
static int e_opt_code_matches(int c, int sw, int nc, const char *header)
{
 if (sw == c)
  return 1;
 if (nc < 0 || c < 0 || c > UCHAR_MAX)
  return 0;
 return toupper(c) == header[nc];
}

static int e_opt_find_text_field(W_OPTSTR *o, int c)
{
 int i;

 for (i = 0; i < o->wn; i++)
  if (e_opt_code_matches(c, o->wstr[i]->sw, o->wstr[i]->nc, o->wstr[i]->header))
   return i;
 return -1;
}

static int e_opt_find_num_field(W_OPTSTR *o, int c)
{
 int i;

 for (i = 0; i < o->nn; i++)
  if (e_opt_code_matches(c, o->nstr[i]->sw, o->nstr[i]->nc, o->nstr[i]->header))
   return i;
 return -1;
}

static int e_opt_find_checkbox(W_OPTSTR *o, int c)
{
 int i;

 for (i = 0; i < o->sn; i++)
  if (e_opt_code_matches(c, o->sstr[i]->sw, o->sstr[i]->nc, o->sstr[i]->header))
   return i;
 return -1;
}

/* Find the radio option named by @c; returns 1 and fills @group / @option. */
static int e_opt_find_radio(W_OPTSTR *o, int c, int *group, int *option)
{
 int i, j;

 for (i = 0; i < o->pn; i++)
  for (j = 0; j < o->pstr[i]->np; j++)
  {
   W_O_SPSWSTR *p = o->pstr[i]->ps[j];
   if (e_opt_code_matches(c, p->sw, p->nc, p->header))
   {
    *group = i;
    *option = j;
    return 1;
   }
  }
 return 0;
}

static int e_opt_find_button(W_OPTSTR *o, int c)
{
 int i;

 for (i = 0; i < o->bn; i++)
  if (e_opt_code_matches(c, o->bstr[i]->sw, o->bstr[i]->nc, o->bstr[i]->header))
   return i;
 return -1;
}

/**
 * e_opt_route_field_key - Act on the key that made the user leave a field.
 *
 * Enter submits the dialog through its default button, Esc cancels it, a
 * navigation key moves the focus, and anything else is offered to the
 * accelerators by the loop.
 */
static void e_opt_route_field_key(W_OPTSTR *o, struct opt_run *r, int x, int y)
{
 e_opt_focus_by_key(o, r, x, y);
 if (r->c == WPE_CR)
  e_opt_submit_default(o, r);
 else if (r->c == WPE_ESC)
  e_opt_cancel(r);
}

/**
 * e_opt_leaving_for_restart - Did a terminal resize end the widget's turn?
 *
 * A resize reaches the focused widget as the key WPE_RESIZE, and by then the
 * terminal layer has already laid the desk out again for the new screen: the
 * cells the widget was drawn in belong to the editor windows now, while the
 * box is torn down and drawn from scratch at the top of e_opt_kst_run.  So
 * the widget must not paint itself "plain" on the way out as it does when
 * the focus moves to a neighbour: its coordinates describe the old layout,
 * and the value of a Goto Line field or the face of an Ok button would stay
 * on the desktop, outside the new box, until something else repaints that
 * cell.
 */
static int e_opt_leaving_for_restart(const struct opt_run *r)
{
 return r->c == WPE_RESIZE;
}

/**
 * e_opt_focus_moved_on - Must the widget be repainted plain on the way out?
 *
 * True when the key moved the focus to another widget of a layout that still
 * stands; the widget then loses its highlight.  Not when the key names the
 * widget itself (it keeps the focus and is run again), nor after a resize
 * (see e_opt_leaving_for_restart).
 */
static int e_opt_focus_moved_on(const struct opt_run *r)
{
 if (e_opt_leaving_for_restart(r))
  return 0;
 return r->c != r->cold;
}

/**
 * e_opt_run_text_field - Let the user edit a text field until a key leaves it.
 *
 * The value is kept unless the user leaves with Esc; a mouse click outside the
 * field is handed to the mouse layer like any other click in the dialog.
 */
static void e_opt_run_text_field(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_WRSTR *w = o->wstr[i];
 int x = o->xa + w->xw;
 int y = o->ya + w->yw;
 char *tmp = MALLOC((w->wmx + 1) * sizeof(char));
 int c, edited;

 r->cold = r->c;
 /* The field holds at most wmx bytes and tmp has room for wmx + 1. */
 if (wpe_field_take(w->txt, tmp, (size_t)w->wmx + 1) != 0)
  tmp[0] = '\0';
 (void) e_field_take_edit();                  /* an edit of another field is none of this one */
 if (!w->df)
  c = e_schreib_leiste_lines(tmp, x, y, w->nw, w->wmx, o->fwt, o->fws,
                           w->lines_key, &w->mem);
 else
  c = e_schr_lst_wsv(tmp, x, y, w->nw, w->wmx, o->fwt, o->fws, w->df, o->f,
                         &w->mem);
 edited = e_field_take_edit();
#if MOUSE
 if (c < 0)
  c = e_opt_mouse(o, c);
#endif
 if (c != WPE_ESC)
 {
  strcpy(w->txt, tmp);
  w->edits += edited;
 }
 r->c = c;
 e_opt_route_field_key(o, r, x, y);
 if (!e_opt_leaving_for_restart(r))
  e_opt_draw_text_field(o, i);
 free(tmp);
 fk_cursor(0);
}

/**
 * e_opt_num_field_resize_take - Keep the typed number through a resize if it is one.
 *
 * A resize tears the box down and draws it again from the field's value, so
 * a number the user had typed survives the resize when the owner accepts it;
 * one it refuses is dropped, and the box shows the last valid value.
 */
static void e_opt_num_field_resize_take(W_OPTSTR *o, W_O_NUMSTR *n, char *text)
{
 if (e_number_field_accept(n, text, o->f) != 0)
  return;
}

/**
 * e_opt_num_field_edit - Edit a number field's digits until a key leaves it
 * with a value the owner accepts.
 * @text: the field's digits, edited in place.
 *
 * Esc, Cancel and the dialog's close mark leave at once and take nothing.  A
 * resize leaves too, keeping the number if it is valid.  Any other key that
 * would leave, a Tab, Enter, an accelerator or a click on another field or
 * on Ok, is held while the typed number is outside its range: the range is
 * on the status row and the user keeps typing where he was, so the box can
 * never be closed with a number the editor cannot use.  The field is drawn
 * where the box is now, so a box dragged by its title while a number is held
 * keeps its field inside it.
 * Return: the key or widget code that left the field.
 */
static int e_opt_num_field_edit(W_OPTSTR *o, W_O_NUMSTR *n, char *text)
{
 int c;

 for (;;)
 {
  c = e_schreib_zif(text, o->xa + n->xw, o->ya + n->yw, n->nw, o->fwt, o->fws,
                        &n->mem);
#if MOUSE
  if (c < 0)
   c = e_opt_mouse(o, c);   /* the mouse first: Cancel and the close mark are Esc */
#endif
  if (c == WPE_ESC)
   return c;
  if (c == WPE_RESIZE)
  {
   e_opt_num_field_resize_take(o, n, text);
   return c;
  }
  if (e_number_field_accept(n, text, o->f) == 0)
   return c;
 }
}

/**
 * e_opt_run_num_field - Let the user edit a numeric field until a key leaves it.
 */
static void e_opt_run_num_field(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_NUMSTR *n = o->nstr[i];
 char text[WPE_NUM_TEXT_SIZE];
 int x, y;
 int c;

 r->cold = r->c;
 WpeNumberToString(n->num, n->nw, text);
 c = e_opt_num_field_edit(o, n, text);
 x = o->xa + n->xw;     /* where the box is now: a drag may have moved it */
 y = o->ya + n->yw;
 r->c = c;
 e_opt_route_field_key(o, r, x, y);
 if (e_opt_focus_moved_on(r))
  e_schr_nzif(n->num, x, y, n->nw, o->fwt);
 fk_cursor(0);
}

/**
 * e_opt_route_checkbox_key - Act on a key pressed while a checkbox has the focus.
 *
 * Space toggles it and keeps the focus (the mark is redrawn at the top of the
 * loop); Enter submits the dialog; Esc cancels it; a navigation key moves the
 * focus; anything else goes to the accelerators.
 */
static void e_opt_route_checkbox_key(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_SSWSTR *s = o->sstr[i];

 if (r->c == ' ')
 {
  s->num = !s->num;
  e_opt_refocus(r);
 }
 else if (r->c == WPE_CR)
  e_opt_submit_default(o, r);
 else if (r->c == WPE_ESC)
  e_opt_cancel(r);
 else
  e_opt_focus_by_key(o, r, o->xa + s->x, o->ya + s->y);
}

/**
 * e_opt_run_checkbox - Activate a checkbox, or focus it and take one key.
 *
 * Activation (a click, an accelerator) flips the box and hands the focus back
 * to where it was.  Focusing highlights the label and waits for the user.
 */
static void e_opt_run_checkbox(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_SSWSTR *s = o->sstr[i];

 if (r->sw == OPT_ACTIVATE)
 {
  s->num = !s->num;
  e_opt_refocus(r);
  return;
 }
 r->cold = r->c;
 e_opt_draw_checkbox_label(o, i, OPT_LOOK_FOCUSED);
 r->c = e_opt_read_key(o);
 if (e_opt_leaving_for_restart(r))
  return;
 e_opt_route_checkbox_key(o, r, i);
 if (e_opt_focus_moved_on(r))
  e_opt_draw_checkbox_label(o, i, OPT_LOOK_PLAIN);
}

/**
 * e_opt_route_radio_key - Act on a key pressed while a radio option has the focus.
 *
 * Space selects the option and keeps the focus.  Enter SELECTS it and submits
 * the dialog (Borland Enter=OK), so Down-to-it + Enter is one move and Space
 * first is optional.  Esc cancels; a navigation key moves the focus; anything
 * else goes to the accelerators.
 */
static void e_opt_route_radio_key(W_OPTSTR *o, struct opt_run *r, int i, int j)
{
 W_O_SPSWSTR *p = o->pstr[i]->ps[j];

 if (r->c == ' ')
 {
  o->pstr[i]->num = j;
  e_opt_refocus(r);
 }
 else if (r->c == WPE_CR)
 {
  o->pstr[i]->num = j;
  e_opt_submit_default(o, r);
 }
 else if (r->c == WPE_ESC)
  e_opt_cancel(r);
 else
  e_opt_focus_by_key(o, r, o->xa + p->x, o->ya + p->y);
}

/**
 * e_opt_run_radio - Activate a radio option, or focus it and take one key.
 */
static void e_opt_run_radio(W_OPTSTR *o, struct opt_run *r, int i, int j)
{
 if (r->sw == OPT_ACTIVATE)
 {
  o->pstr[i]->num = j;
  e_opt_refocus(r);
  return;
 }
 r->cold = r->c;
 e_opt_draw_radio_label(o, i, j, OPT_LOOK_FOCUSED);
 r->c = e_opt_read_key(o);
 if (e_opt_leaving_for_restart(r))
  return;
 e_opt_route_radio_key(o, r, i, j);
 if (e_opt_focus_moved_on(r))
  e_opt_draw_radio_label(o, i, j, OPT_LOOK_PLAIN);
}

/**
 * e_opt_activate_button - Press a button and act on what its action answers.
 *
 * A button without an action ends the dialog with the button's own code
 * (Ok / Cancel).  An action that returns a positive value ends the dialog
 * with it; zero keeps the dialog open with the focus back where it was; a
 * negative value means the action floated an overlay over the dialog (a
 * scrollable picker) and wants the whole box repainted in place, because the
 * overlay's own restore cannot rebuild it under the panel/schirm split.
 */
static int e_opt_activate_button(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_BTTSTR *b = o->bstr[i];

 if (b->costs && e_opt_ask_scrolls(o) && e_opt_unseen(o))
 {
  e_opt_refuse_unseen(o, r, i);
  return OPT_CONTINUE;
 }
 if (b->fkt == NULL)
 {
  r->ret = b->sw;
  r->c = WPE_ESC;
  return OPT_CONTINUE;
 }
 r->ret = b->fkt(o->f);
 if (r->ret > 0)
 {
  r->c = WPE_ESC;
  return OPT_CONTINUE;
 }
 if (r->ret < 0)
  return OPT_RESTART;
 e_opt_refocus(r);
 e_opt_draw_button(o, i, OPT_LOOK_PLAIN);
 return OPT_CONTINUE;
}

/**
 * e_opt_text_scroll_rows - How many rows the words of a cut question go on for this key.
 * @o: the dialog; @c: the key.
 * Return: -1 for Up, 1 for Down, a page for PgUp and PgDn, 0 for any other key and for a box
 * whose words the screen does not cut.
 */
static int e_opt_text_scroll_rows(const W_OPTSTR *o, int c)
{
 int page = e_opt_words_in_view(o) - 1;   /* the rows of words in view, less one that stays for the eye */

 if (!e_opt_ask_scrolls(o) || o->box == NULL || o->box->fits)
  return(0);
 if (page < 1)
  page = 1;
 if (c == CUP)
  return(-1);
 if (c == CDO)
  return(1);
 if (c == WPE_SCROLL_UP || c == WPE_SCROLL_DOWN)       /* a step of the wheel never goes past what is in view */
  return((c == WPE_SCROLL_UP ? -1 : 1) * (page < E_OPT_WHEEL_ROWS ? page : E_OPT_WHEEL_ROWS));
 if (c == BUP)
  return(-page);
 if (c == BDO)
  return(page);
 return(0);
}

/**
 * e_opt_route_button_key - Act on a key pressed while a button has the focus.
 *
 * Enter presses this button, Esc cancels the dialog, a navigation key moves
 * the focus, anything else goes to the accelerators.
 */
static void e_opt_route_button_key(W_OPTSTR *o, struct opt_run *r, int i)
{
 W_O_BTTSTR *b = o->bstr[i];
 int rows = e_opt_text_scroll_rows(o, r->c);

 if (rows != 0)
 {
  e_opt_scroll_text(o, o->box, rows);
  r->c = b->sw;
  r->sw = OPT_FOCUS;
  return;
 }
 if (r->c == WPE_CR)
  e_opt_press_button(o, r, i);
 else if (r->c == WPE_ESC)
  e_opt_cancel(r);
 else
  e_opt_focus_by_key(o, r, o->xa + b->x, o->ya + b->y);
}

/**
 * e_opt_run_button - Press a button, or focus it and take one key.
 *
 * Returns OPT_RESTART when the button's action asks for an in-place redraw of
 * the dialog, OPT_CONTINUE otherwise.
 */
static int e_opt_run_button(W_OPTSTR *o, struct opt_run *r, int i)
{
 e_opt_draw_button(o, i, OPT_LOOK_FOCUSED);
 if (r->sw == OPT_ACTIVATE)
  return e_opt_activate_button(o, r, i);
 r->cold = r->c;
 r->c = e_opt_read_key(o);
 if (e_opt_leaving_for_restart(r))      /* the box may have been built again: this button's index means nothing now */
  return OPT_CONTINUE;
 e_opt_route_button_key(o, r, i);
 if (e_opt_focus_moved_on(r))
  e_opt_draw_button(o, i, OPT_LOOK_PLAIN);
 return OPT_CONTINUE;
}

/**
 * e_opt_is_move_key - Is @c the key that starts the keyboard move mode?
 *
 * Alt-F2 with the classic key style, Ctrl-L with the CUA style.
 */
static int e_opt_is_move_key(W_OPTSTR *o, int c)
{
 return wpe_binding_action(c, wpe_binding_style(o->f->ed->edopt),
                           WPE_CTX_DIALOG_MOVE) == WPE_ACT_SIZE_MOVE;
}

static int e_opt_only_ok(const W_OPTSTR *o);
/**
 * e_opt_ask_scrolls - Is this a question that scrolls when the screen cuts it?
 * @o: the dialog.
 * Return: 1 for a box that asks for a yes or a no (the quit boxes, which answer by letter unseen, and
 * the messages with only an Ok are not), else 0.
 */
static int e_opt_ask_scrolls(const W_OPTSTR *o)
{
 int i;

 if (o->ask == NULL || o->clipped_answers || e_opt_only_ok(o))
  return(0);
 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->costs)
   return(1);                      /* its owner named an answer that costs something: it scrolls */
 return(0);
}

/** e_opt_row_is_blank - Is there nothing to read in this row of a box's words? */
static int e_opt_row_is_blank(const W_O_TXTSTR *row)
{
 return(row->txt == NULL || row->txt[strspn(row->txt, " ")] == '\0');
}

/**
 * e_opt_unseen - Has a row of the words of this box not yet been in view?
 * @o: the dialog.
 * Return: 1 when a row with something to read was never drawn on the screen, else 0.
 */
static int e_opt_unseen(const W_OPTSTR *o)
{
 int i;

 if (o->tn > E_OPT_SEEN_MAX)
  return(1);                       /* more rows than the table holds: not every one can have been in view */
 for (i = 0; i < o->tn; i++)
  if (!o->words_viewed[i] && !e_opt_row_is_blank(o->tstr[i]))
   return(1);
 return(0);
}

/**
 * e_opt_widget_extent - Where the widget with code @c stands in the frame.
 * @o: the dialog; @c: the code a widget answers to (its sw).
 * @x: out, the first column; @y: out, the row; @w: out, the cells it paints.
 * Return: 1 when a widget has that code, else 0.
 *
 * A labelled field counts as one widget, from its label to the end of its entry.
 */
static int e_opt_widget_extent(W_OPTSTR *o, int c, int *x, int *y, int *w)
{
 int i, j;

 if (c <= 0)
  return(0);
 for (i = 0; i < o->wn; i++)
  if (o->wstr[i]->sw == c)
  {
   *x = o->wstr[i]->xt;  *y = o->wstr[i]->yw;
   *w = o->wstr[i]->xw + o->wstr[i]->nw - o->wstr[i]->xt;
   return(1);
  }
 for (i = 0; i < o->nn; i++)
  if (o->nstr[i]->sw == c)
  {
   *x = o->nstr[i]->xt;  *y = o->nstr[i]->yw;
   *w = o->nstr[i]->xw + o->nstr[i]->nw - o->nstr[i]->xt;
   return(1);
  }
 for (i = 0; i < o->sn; i++)
  if (o->sstr[i]->sw == c)
  {
   *x = o->sstr[i]->x;  *y = o->sstr[i]->y;
   *w = e_opt_glyph_hit_width(o->sstr[i]->header);
   return(1);
  }
 for (i = 0; i < o->pn; i++)
  for (j = 0; j < o->pstr[i]->np; j++)
   if (o->pstr[i]->ps[j]->sw == c)
   {
    *x = o->pstr[i]->ps[j]->x;  *y = o->pstr[i]->ps[j]->y;
    *w = e_opt_glyph_hit_width(o->pstr[i]->ps[j]->header);
    return(1);
   }
 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->sw == c)
  {
   *x = o->bstr[i]->x;  *y = o->bstr[i]->y;
   *w = (int)strlen(o->bstr[i]->header);
   return(1);
  }
 return(0);
}

/**
 * e_opt_shift_contents - Move every widget of the dialog by @dx columns and @dy rows.
 * @o: the dialog.
 *
 * The widgets' places are relative to the frame, so a scroll is a shift of
 * them all; what a field holds, a switch or a number stays as it was.
 */
static void e_opt_shift_contents(W_OPTSTR *o, int dx, int dy)
{
 int i, j;

 for (i = 0; i < o->tn; i++)
 {
  o->tstr[i]->x += dx;  o->tstr[i]->y += dy;
 }
 for (i = 0; i < o->wn; i++)
 {
  o->wstr[i]->xt += dx;  o->wstr[i]->xw += dx;
  o->wstr[i]->yt += dy;  o->wstr[i]->yw += dy;
 }
 for (i = 0; i < o->nn; i++)
 {
  o->nstr[i]->xt += dx;  o->nstr[i]->xw += dx;
  o->nstr[i]->yt += dy;  o->nstr[i]->yw += dy;
 }
 for (i = 0; i < o->sn; i++)
 {
  o->sstr[i]->x += dx;  o->sstr[i]->y += dy;
 }
 for (i = 0; i < o->pn; i++)
  for (j = 0; j < o->pstr[i]->np; j++)
  {
   o->pstr[i]->ps[j]->x += dx;  o->pstr[i]->ps[j]->y += dy;
  }
 for (i = 0; i < o->bn; i++)
 {
  o->bstr[i]->x += dx;  o->bstr[i]->y += dy;
 }
}

/**
 * e_opt_scroll_to - Choose how far the contents of a cut frame are scrolled in one direction.
 * @have: the scroll now; @first: where the focused widget starts; @size: its cells;
 * @room: the cells of the frame between its borders; @most: the largest scroll.
 * Return: the scroll that shows the widget, changed as little as it can be.
 */
static int e_opt_scroll_to(int have, int first, int size, int room, int most)
{
 int want = have;

 if (first < 1 || size >= room)           /* before the left edge, or too wide to show whole: its start */
  want = have + (first - 1);
 else if (first + size - 1 > room)
  want = have + (first + size - 1 - room);
 if (want > most)
  want = most;
 if (want < 0)
  want = 0;
 return(want);
}

/** The least cells a text entry is shown in when the frame is too narrow for the width its author gave. */
#define E_OPT_ENTRY_LEAST 6

/**
 * e_opt_fit_entries - Narrow the text entries a cut frame cannot hold, and widen them when it can.
 * @o: the dialog, its frame as the layout owner placed it.
 *
 * What the user gets: Find on a 40 column screen shows its entry as wide as
 * the box allows (the text scrolls inside it as it does in any narrow field)
 * and not no entry at all.
 */
static void e_opt_fit_entries(W_OPTSTR *o)
{
 int i, room, want;

 room = o->xe - o->xa - 1 - 2;          /* the cells between the borders, less the cleared one each side */
 for (i = 0; i < o->wn; i++)
 {
  W_O_WRSTR *w = o->wstr[i];

  want = w->nw_full;
  if (o->box != NULL && !o->box->fits && w->xw - w->xt + want > room)
   want = room - (w->xw - w->xt);
  if (want < E_OPT_ENTRY_LEAST)
   want = E_OPT_ENTRY_LEAST < w->nw_full ? E_OPT_ENTRY_LEAST : w->nw_full;
  w->nw = want;
 }
}

/** e_opt_shift_words - Move the rows of words of a question by @dy rows. */
static void e_opt_shift_words(W_OPTSTR *o, int dy)
{
 int i;

 for (i = 0; i < o->tn; i++)
  o->tstr[i]->y += dy;
}

/** e_opt_shift_pinned - Move the buttons and the check box of a question by @dy rows. */
static void e_opt_shift_pinned(W_OPTSTR *o, int dy)
{
 int i;

 for (i = 0; i < o->bn; i++)
  o->bstr[i]->y += dy;
 for (i = 0; i < o->sn; i++)
  o->sstr[i]->y += dy;
}

/** e_opt_btn_top - The first row of the buttons and the check box of a question, now. */
static int e_opt_btn_top(const W_OPTSTR *o)
{
 int i, top = 1 << 20;

 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->y < top)
   top = o->bstr[i]->y;
 for (i = 0; i < o->sn; i++)
  if (o->sstr[i]->y < top)
   top = o->sstr[i]->y;
 return(top);
}

/**
 * e_opt_words_in_view - How many rows of words a cut question shows above its pinned buttons.
 * @o: the question, its buttons pinned.
 * Return: the rows, 0 or less when none fits.
 *
 * The words open from row 2 and, scrolled, stand from row 1 to the row two above the buttons (the one above
 * them stays blank): the drawing hides a row only from one above the buttons on.  The drawing, the scroll,
 * the page and the wheel all take their rows from here, so none of them can step over a row.
 */
static int e_opt_words_in_view(const W_OPTSTR *o)
{
 return(e_opt_btn_top(o) - 2);
}

/**
 * e_opt_words_most - How far the words of a cut question can scroll.
 * @o: the question, its buttons pinned.
 * Return: the rows, 0 when all its words fit above the buttons.
 */
static int e_opt_words_most(const W_OPTSTR *o)
{
 int i, last = 0, room = e_opt_btn_top(o) - 2;     /* a blank row stands above the buttons */

 for (i = 0; i < o->tn; i++)
  if (o->tstr[i]->y + o->vy > last)
   last = o->tstr[i]->y + o->vy;
 return(last > room ? last - room : 0);
}

/**
 * e_opt_words_least - How far the words of a cut question are scrolled at the least.
 * @o: the question, its buttons pinned.
 *
 * What the user gets: a question too long for the screen begins with its first words.  The blank row above
 * them, which a question that fits has, would take the one row a small screen may have for them.
 * Return: the rows, 0 when all its words fit.
 */
static int e_opt_words_least(const W_OPTSTR *o)
{
 int i, first = 1 << 20, most = e_opt_words_most(o);

 for (i = 0; i < o->tn; i++)
  if (o->tstr[i]->y + o->vy < first)
   first = o->tstr[i]->y + o->vy;
 return(first - 1 < most ? first - 1 : most);
}

/**
 * e_opt_settle_ask - Pin the buttons of a cut question in view and keep its words where they scroll.
 * @o: the question.
 * Return: 1 when something moved.
 *
 * What the user gets: Yes, No and Cancel are always on the screen, and Up, Down, PgUp and PgDn move the
 * words above them.
 */
static int e_opt_settle_ask(W_OPTSTR *o)
{
 int frame_h = o->ye - o->ya + 1;
 int cut = o->box->place.h > frame_h ? o->box->place.h - frame_h : 0;
 int vy, changed = 0;

 o->words_only = 1;
 if (cut != o->pin_y)
 {
  e_opt_shift_pinned(o, o->pin_y - cut);
  o->pin_y = cut;
  changed = 1;
 }
 vy = o->vy;
 if (vy > e_opt_words_most(o))
  vy = e_opt_words_most(o);
 if (vy < e_opt_words_least(o))
  vy = e_opt_words_least(o);
 if (vy != o->vy)
 {
  e_opt_shift_words(o, o->vy - vy);
  o->vy = vy;
  changed = 1;
 }
 return(changed);
}

/**
 * e_opt_settle_view - Scroll the contents of a dialog so the widget that has the focus is in view.
 * @o: the dialog, its frame (xa..ye) as the layout owner placed it.
 *
 * What the user gets: a dialog the screen cannot hold whole shows the part
 * that holds the focus, and moves as Tab goes on, as other programs scroll a
 * form.  A frame that fits shows the dialog as it was drawn.
 * Return: 1 when the contents moved, else 0.
 */
static int e_opt_settle_view(W_OPTSTR *o)
{
 int x, y, w, vx, vy;
 int frame_w, frame_h, most_x, most_y;

 if (o->box == NULL || (o->ask != NULL && !e_opt_ask_scrolls(o)))
  return(0);
 if (e_opt_ask_scrolls(o))
  return(e_opt_settle_ask(o));
 frame_w = o->xe - o->xa + 1;
 frame_h = o->ye - o->ya + 1;
 e_opt_fit_entries(o);
 most_x = o->box->place.w > frame_w ? o->box->place.w - frame_w : 0;
 most_y = o->box->place.h > frame_h ? o->box->place.h - frame_h : 0;
 vx = o->vx;
 vy = o->vy;
 if (e_opt_widget_extent(o, o->focus_sw, &x, &y, &w))
 {
  vx = e_opt_scroll_to(vx, x - 1, w + 2, frame_w - 2, most_x);   /* the cell each side of it is cleared */
  vy = e_opt_scroll_to(vy, y, 1, frame_h - 2, most_y);
 }
 else
 {
  vx = vx > most_x ? most_x : vx;
  vy = vy > most_y ? most_y : vy;
 }
 if (vx == o->vx && vy == o->vy)
  return(0);
 e_opt_shift_contents(o, o->vx - vx, o->vy - vy);
 o->vx = vx;
 o->vy = vy;
 return(1);
}

/**
 * e_opt_unscroll - Give every widget back the place and the width its author gave it.
 * @o: the dialog, closed or about to close.
 *
 * What the user gets: a dialog that was scrolled on a small screen opens at
 * its first place when it is run again, and the code that reads its fields
 * afterwards finds the entries as wide as it made them.
 */
static void e_opt_unscroll(W_OPTSTR *o)
{
 int i;

 if (o->words_only)
 {
  e_opt_shift_words(o, o->vy);
  e_opt_shift_pinned(o, o->pin_y);
 }
 else
  e_opt_shift_contents(o, o->vx, o->vy);
 o->vx = 0;
 o->vy = 0;
 o->pin_y = 0;
 o->words_only = 0;
 o->focus_sw = 0;
 for (i = 0; i < o->wn; i++)
  o->wstr[i]->nw = o->wstr[i]->nw_full;
}

/**
 * e_opt_box_draw - Draw the dialog where the layout owner placed it.
 * @box: the dialog's box.
 *
 * The owner calls this when the dialog opens, after a resize (it places the
 * dialog by its rule for the new screen first) and when a picker that floated
 * over the dialog has gone.  The frame, the widgets and their marks are all
 * painted from the dialog's own state, so what the user typed is kept.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_opt_box_draw(WpeBox *box)
{
 W_OPTSTR *o = box->self;

 o->xa = box->at.bx_left;
 o->ya = box->at.bx_top;
 o->xe = box->at.bx_right;
 o->ye = box->at.bx_bottom;
 e_opt_settle_view(o);
 if (wpe_box_frame(box, o->name, o->frt, o->ftt, o->frs) != 0)
 {
  o->pic = NULL;
  return(WPE_BOX_NO_MEMORY);
 }
 o->pic = box->pic;
 e_opt_draw_widgets(o);
 e_opt_draw_marks(o);
 if (o->letters_off)
  e_opt_say_how(o);                  /* before he presses anything: his keys are text here */
 e_refresh();
 return(WPE_BOX_DRAWN);
}

/**
 * e_opt_box_init - Give the dialog its placement rule and its draw hook.
 * @o: the dialog, with the size its author gave it in xa..ye.
 * @box: receives the box.
 *
 * The dialog is centred on the window under it, as it has been since 1.5.30a.
 */
static void e_opt_box_init(W_OPTSTR *o, WpeBox *box)
{
 memset(box, 0, sizeof *box);
 box->what = "a dialog";
 box->self = o;
 box->draw = e_opt_box_draw;
 box->refresh = e_opt_box_refresh;
 box->uncovered = e_opt_box_uncovered;
 box->place.anchor = WPE_BOX_CENTRED_WINDOW;
 box->place.w = o->xe - o->xa + 1;
 box->place.h = o->ye - o->ya + 1;
 o->box = box;
 o->laid_cols = MAXSCOL;
 o->laid_rows = MAXSLNS;
 o->laid_cut = wpe_grid_is_cut();
}

/**
 * e_opt_refocus_first - Put the focus on the dialog's first widget.
 *
 * For a dialog that has focused nothing yet (c == 0 lets the layout pick the
 * first widget), in FOCUS mode: a redraw is not a click, so the widget it
 * lands on is highlighted, never toggled -- a resize used to flip the first
 * checkbox.  After a resize the focus stays where it was (e_opt_keep_focus).
 */
static void e_opt_refocus_first(W_OPTSTR *o, struct opt_run *r)
{
 r->c = e_get_opt_sw(CDO, 0, 0, o);
 r->cold = r->c;
 r->sw = OPT_FOCUS;
}

/**
 * e_opt_only_ok - Is this a box with one button and nothing else to choose?
 * @o: the dialog.
 * Return: 1 for a message the user can only acknowledge, else 0.
 *
 * What the user gets: a message box on a screen too small to draw its Ok still
 * closes with Enter, as the bottom row says.  There is nothing in it to say
 * yes to.
 */
static int e_opt_only_ok(const W_OPTSTR *o)
{
 return(o->bn == 1 && o->wn == 0 && o->nn == 0 && o->sn == 0 && o->pn == 0);
}

/**
 * e_opt_answers_clipped - Does this key answer a question the screen cannot draw?
 * @o: the dialog; @c: the key.
 * Return: 1 for the letter or the code of one of the buttons of a box marked
 * to be answered unseen (the quit boxes), and for Enter, which then means
 * Cancel and never a yes; 0 for every other dialog and key.
 *
 * What the user gets: the box the user asked for with Alt-X can be answered
 * at any size of the screen, even when its frame was cut and its buttons
 * cannot be drawn.  Any other question whose words are not on the screen
 * takes Esc alone: nobody answers what they cannot read.
 */
static int e_opt_answers_clipped(const W_OPTSTR *o, int c)
{
 if (o->ask == NULL)
  return 0;
 if (!o->clipped_answers && !e_opt_only_ok(o))
  return 0;
 return(c == WPE_CR || e_opt_find_button((W_OPTSTR *)o, c) >= 0);
}

/**
 * e_opt_keep_focus - Give the focus back to the widget that had it.
 * @o: the dialog; @r: the loop's state.
 *
 * After a resize, or when a picker floated over the dialog, the dialog is
 * drawn again and the focus stays where the user left it, in FOCUS mode (a
 * redraw is not a click).  A box whose default is Cancel keeps Enter on
 * Cancel: the redraw never moves it to the first button.  A dialog that has
 * not focused anything yet starts on its first widget.
 */
static int e_opt_has_focus(const struct opt_run *r)
{
 return(r->cold != 0 && r->cold != WPE_RESIZE);
}

static void e_opt_keep_focus(W_OPTSTR *o, struct opt_run *r)
{
 if (e_opt_has_focus(r))
  e_opt_refocus(r);
 else
  e_opt_refocus_first(o, r);
}

/**
 * e_opt_follow_focus - Scroll a cut dialog to the widget that has the focus.
 * @o: the dialog; @box: its box; @c: the code of the widget that has it now.
 *
 * What the user gets: Tab in a dialog the screen cannot hold whole moves the
 * contents until the field he is in is on the screen.
 */
static void e_opt_follow_focus(W_OPTSTR *o, WpeBox *box, int c)
{
 int x, y, w;

 if (!e_opt_widget_extent(o, c, &x, &y, &w))
  return;
 if (e_opt_ask_scrolls(o))
 {
  o->focus_sw = c;       /* the buttons of a question are pinned in view: the focus moves nothing */
  return;
 }
 o->focus_sw = c;
 if (box->fits || (o->ask != NULL && !e_opt_ask_scrolls(o)))
  return;
 if (e_opt_settle_view(o))
  wpe_box_redraw(box);
}

/** e_opt_show_focus - Bring the widget with the focus into view, then draw the marks of the dialog. */
static void e_opt_show_focus(W_OPTSTR *o, WpeBox *box, int c)
{
 e_opt_follow_focus(o, box, c);
 e_opt_draw_marks(o);
}

/**
 * e_opt_words_at - Would there be anything to read with the words scrolled this far?
 * @o: the question; @vy: how far.
 * Return: 1 when a row in view has words, or no row of them fits at all.
 */
static int e_opt_words_at(const W_OPTSTR *o, int vy)
{
 int i, row, view = e_opt_words_in_view(o);

 if (view < 1)
  return(1);
 for (i = 0; i < o->tn; i++)
 {
  row = o->tstr[i]->y + o->vy - vy;
  if (row >= 1 && row <= view && !e_opt_row_is_blank(o->tstr[i]))
   return(1);
 }
 return(0);
}

/**
 * e_opt_scroll_text - Scroll the words of a cut question by rows.
 * @o: the dialog; @box: its box; @dy: the rows to go on, negative to go back.
 *
 * What the user gets: Up, Down, PgUp and PgDn show the rest of a question the screen cuts, and the
 * rows he sees are the rows the Yes waits for.  On a screen with room for one row a step passes over
 * the blank row between two sentences: the box never stands there without words.
 * Return: 1 when the contents moved, else 0.
 */
static int e_opt_scroll_text(W_OPTSTR *o, WpeBox *box, int dy)
{
 int most = e_opt_words_most(o);
 int want = o->vy + dy;

 if (want > most)
  want = most;
 if (want < 0)
  want = 0;
 while (want > 0 && want < most && !e_opt_words_at(o, want))
  want += dy < 0 ? -1 : 1;
 if (want == o->vy)
  return(0);
 e_opt_shift_words(o, o->vy - want);
 o->vy = want;
 wpe_box_redraw(box);
 return(1);
}

/**
 * e_opt_wait_esc_or_resize - Hold a dialog the screen cannot show.
 * @o: the dialog.
 *
 * When the frame had to be clipped, nothing in it is safe to operate, so
 * every key is swallowed until the user gives up (Esc) or the terminal grows
 * (a resize, after which the owner has laid the box out again).
 */
static int e_opt_wait_esc_or_resize(W_OPTSTR *o)
{
 int c;

 do
  c = e_opt_getch(o);
 while (c != WPE_ESC && c != WPE_RESIZE && !e_opt_answers_clipped(o, c));
 return c;
}

/**
 * e_opt_has_widget - Is there a widget in the dialog now that the code @c names?
 * @o: the dialog; @c: a widget code (what the focus is kept by).
 *
 * Fields, switches, radio options and buttons are all asked: a dialog that builds its buttons again keeps its
 * fields, and the focus on one of them is never taken for a button that went.
 */
static int e_opt_has_widget(W_OPTSTR *o, int c)
{
 int group, option;

 return e_opt_find_text_field(o, c) >= 0 || e_opt_find_num_field(o, c) >= 0 ||
        e_opt_find_checkbox(o, c) >= 0 || e_opt_find_radio(o, c, &group, &option) ||
        e_opt_find_button(o, c) >= 0;
}

/**
 * e_opt_settle_after_reflow - What the loop settles when the dialog built its words and buttons again.
 * @o: the dialog; @r: the loop's state.
 *
 * The focus is kept by the widget's code: a widget that is gone gives it to the new layout's default (Cancel,
 * or the button Enter is for), and it does not go back to a button that returns when the screen grows.  His
 * Tab chose nothing in a layout he has not seen, and the quiet second of a question the program opened for
 * him begins again: the words and the buttons are new to him, so a key typed before they were drawn answers
 * nothing.  It runs after a size that fits and on the way out of a hold alike.
 */
static void e_opt_settle_after_reflow(W_OPTSTR *o, struct opt_run *r)
{
 o->reflowed = 0;
 if (e_opt_has_focus(r) && !e_opt_has_widget(o, r->cold))
 {
  r->cold = o->crsw;
  e_opt_refocus(r);
 }
 if (o->guarded)
  wpe_paint_quiet_restart();
 if (o->ask != NULL)
  wpe_paint_ask_again(o->ask);       /* a key sent with the new size, before the box was drawn, answers nothing */
}

/**
 * e_opt_hold_clipped - Hold the dialog while the screen is too small for it.
 * @o: the dialog; @box: its box; @r: the loop's state.
 *
 * A dialog the frame of which was cut shows no widget that could be
 * operated, so the keys are swallowed until the user gives up (Esc, the
 * answer is then WPE_ESC) or the screen is made big enough, when the dialog
 * is whole again with the focus on its first widget.
 * Return: WPE_ESC when the user gave up, else 0.
 */
static int e_opt_hold_clipped(W_OPTSTR *o, WpeBox *box, struct opt_run *r)
{
 int c;

 if (o->ask == NULL || e_opt_ask_scrolls(o))     /* a form scrolls to the focus, a question is scrolled by hand */
 {
  e_opt_keep_focus(o, r);
  return(0);
 }
 while (!box->fits)
 {
  c = e_opt_wait_esc_or_resize(o);
  if (c == WPE_ESC)
   return(WPE_ESC);
  if (c != WPE_RESIZE)
  {
   if (c == WPE_CR && e_opt_only_ok(o))
    r->c = o->bstr[0]->sw;                 /* the one Ok there is */
   else
    r->c = (c == WPE_CR) ? WPE_ESC : c;    /* answered unseen: Enter is never a yes */
   r->sw = OPT_ACTIVATE;
   if (r->c == WPE_ESC)
    e_opt_cancel(r);                       /* Cancel is the answer Esc gives */
   return(0);
  }
 }
 if (o->reflowed)                          /* the dialog was built again while it was held */
  e_opt_settle_after_reflow(o, r);
 e_opt_keep_focus(o, r);
 return(0);
}

/**
 * e_opt_after_resize - The owner laid the dialog out again: go on.
 * @o: the dialog; @box: its box; @r: the loop's state.
 *
 * The owner has placed the dialog for the new screen and drawn its frame
 * and widgets; what a field held while the key arrived is drawn again here,
 * and the focus stays on the widget that had it.
 * Return: WPE_ESC when the new screen is too small and the user gave up.
 */
static int e_opt_after_resize(W_OPTSTR *o, WpeBox *box, struct opt_run *r)
{
 e_opt_draw_widgets(o);
 if (o->reflowed)
  e_opt_settle_after_reflow(o, r);
 e_opt_keep_focus(o, r);
 if (!box->fits)
  return(e_opt_hold_clipped(o, box, r));
 return(0);
}

/**
 * e_opt_redraw_in_place - Draw the dialog again where it stands.
 * @o: the dialog; @box: its box; @r: the loop's state.
 *
 * A button's action floated a picker over the dialog and the picker's own
 * restore cannot rebuild the dialog under it; the owner draws the dialog
 * again at the place the user left it, without centring it anew.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_opt_redraw_in_place(W_OPTSTR *o, WpeBox *box, struct opt_run *r)
{
 WpeBoxDrawn drawn = wpe_box_redraw(box);

 e_opt_keep_focus(o, r);
 return(drawn);
}

/**
 * e_opt_close - Take the box off the screen and give the editor back.
 */
static void e_opt_close(W_OPTSTR *o, WpeBox *box)
{
 e_close_view(box->pic, 1);
 box->pic = NULL;
 o->pic = NULL;
 o->box = NULL;
 e_mouse_flush();
 e_repaint_desk_nopic(o->f->ed->f[o->f->ed->mxedt]);
 wpe_box_close(box);
}

/**
 * e_opt_dialog_refused_by_test - Does a test ask this dialog not to draw?
 *
 * Only with the test guard and XWPE_TEST_FAULT=dialog-not-drawn:N: the Nth
 * option dialog of the run is not drawn, as when no memory is there for its
 * background, so a row can show what a caller does with a dialog nobody saw.
 */
static int e_opt_dialog_refused_by_test(void)
{
   static int boxes;
   int nth = wpe_test_fault_count(WPE_TEST_FAULT_DIALOG_NOT_DRAWN);

   if (nth == 0)
      return(0);
   boxes++;
   return(boxes == nth);
}

static int e_opt_kst_run(W_OPTSTR *o, int refuse)
{
   struct opt_run r;
   WpeBox box;
   int i, j;

   r.c = o->bgsw;
   r.cold = 0;
   r.sw = OPT_FOCUS;
   r.ret = 0;
   fk_cursor(0);
   e_opt_box_init(o, &box);
   if (refuse || wpe_box_open(&box) != WPE_BOX_DRAWN)
   {
      o->box = NULL;
      e_error(e_msg[ERR_LOWMEM], 0, o->f->fb);
      return(-1);
   }
   if(!r.c) r.c = e_get_opt_sw(CDO, 0, 0, o);
   r.cold = r.c;
   if (!box.fits && e_opt_hold_clipped(o, &box, &r) == WPE_ESC)
   {
      e_opt_close(o, &box);
      return(WPE_ESC);
   }
   /* The loop ends on Esc in activate mode only: Esc in focus mode names the
      Cancel button (its code is WPE_ESC) and merely focuses it. */
   while (r.c != WPE_ESC || r.sw == OPT_FOCUS)
   {
      if (r.c == WPE_RESIZE)
      {
         if (e_opt_after_resize(o, &box, &r) == WPE_ESC)
         {
            e_opt_close(o, &box);
            return(WPE_ESC);
         }
         continue;
      }
      e_opt_show_focus(o, &box, r.c);
      if (e_opt_is_move_key(o, r.c))
      {
         e_opt_move(o);
         e_opt_refocus(&r);
         continue;
      }
      i = e_opt_find_text_field(o, r.c);
      if (i >= 0)
      {
         e_opt_run_text_field(o, &r, i);
         continue;
      }
      i = e_opt_find_num_field(o, r.c);
      if (i >= 0)
      {
         e_opt_run_num_field(o, &r, i);
         continue;
      }
      i = e_opt_find_checkbox(o, r.c);
      if (i >= 0)
      {
         e_opt_run_checkbox(o, &r, i);
         continue;
      }
      if (e_opt_find_radio(o, r.c, &i, &j))
      {
         e_opt_run_radio(o, &r, i, j);
         continue;
      }
      i = e_opt_find_button(o, r.c);
      if (i >= 0)
      {
         if (e_opt_run_button(o, &r, i) == OPT_RESTART)
         {
            /* In place: the dialog keeps the position the user gave it. */
            if (e_opt_redraw_in_place(o, &box, &r) != WPE_BOX_DRAWN)
            {
               e_error(e_msg[ERR_LOWMEM], 0, o->f->fb);
               e_opt_close(o, &box);
               return(-1);
            }
         }
         continue;
      }
      e_opt_refocus(&r);
   }
   e_opt_close(o, &box);
   return(r.ret);
}

static int e_opt_kst_as(W_OPTSTR *o, WpeTestCtx kind);

/* What the run of a box gives back when there was no answer: the box could not
   be drawn, or a button asked for a redraw there was no memory for. */
#define E_OPT_NOT_ANSWERED (-1)

/**
 * e_opt_dialog_answer - What a dialog's callers are told of a run.
 * @ret: what the run gave.
 *
 * A dialog nobody answered is the Cancel every caller already handles: a
 * caller that took anything but Esc for "OK" applied options nobody saw.
 * Return: Esc for a run with no answer, else @ret.
 */
static int e_opt_dialog_answer(int ret)
{
   if (ret == E_OPT_NOT_ANSWERED)
      return(WPE_ESC);
   return(ret);
}

/* e_opt_kst - public entry to the modal dialog/picker/menu engine.  The box
   owns the screen for its whole lifetime, so program output, a stop, a reply or
   a server update arriving mid-dialog waits for it to close instead of drawing
   under it.  This box pushes no window onto the editor stack; the layout owner
   (wpe_box_open) tells the screen's owner (we_paint.c) and lays the box out
   again when the screen changes size.  A dialog that could not be drawn answers
   Esc, after "Not Enough Memory" said why. */
int e_opt_kst(W_OPTSTR *o)
{
   return(e_opt_dialog_answer(e_opt_kst_as(o, WPE_TEST_CTX_DIALOG)));
}

/**
 * e_opt_kst_message - Run a message box built on the dialog engine.
 * @o: the box.
 *
 * The same box as a dialog for the user; a test watching the editor's state
 * is told the keys now answer a message (Ok, Yes, No) and not a dialog.  The
 * box asks a question, so it takes only a key pressed after it was shown:
 * "Close, then n" typed in one burst no longer gives a file's edits up
 * unseen, and the box saying nothing about the key it ignored is the sign.
 * Return: the button's key; E_OPT_NOT_ANSWERED (-1) when the box could not be
 * drawn, which e_message_box reads as Esc.
 */
static int e_opt_kst_asking(W_OPTSTR *o, WpeAsk *ask);

int e_opt_kst_message(W_OPTSTR *o)
{
   WpeAsk ask = WPE_ASK(o->name);

   return(e_opt_kst_asking(o, &ask));
}

/**
 * e_opt_kst_series - Run a message box that is one of a series the user
 * answers on purpose.
 * @o: the box.
 *
 * The "Replace this occurrence?" of a Find/Replace is asked once per hit and
 * the user answers a row of them, "y y y" typed at once, as he types into a
 * field.  The box is the same message box, but it carries a question of the
 * series kind, so the screen's owner drops nothing typed before it.
 * Return: as e_opt_kst_message.
 */
int e_opt_kst_series(W_OPTSTR *o)
{
   WpeAsk ask = WPE_ASK_SERIES(o->name);

   return(e_opt_kst_asking(o, &ask));
}

/**
 * e_opt_kst_asking - Run the message box @o with @ask as the question it asks.
 * Return: as e_opt_kst_message.
 */
static int e_opt_kst_asking(W_OPTSTR *o, WpeAsk *ask)
{
   int ret;

   o->ask = ask;
   ask->keeps_letters = o->letters_off;
   ret = e_opt_kst_as(o, WPE_TEST_CTX_MESSAGE);
   o->ask = NULL;
   return(ret);
}

/* What a box with no title is called in the words about it. */
#define E_OPT_NAMELESS "A dialog"

/* One run of a box, as the key gate is handed it. */
typedef struct
{
   W_OPTSTR   *o;
   WpeTestCtx kind;
   int        refuse;
   int        ret;
} EOptRun;

/**
 * e_opt_run_work - Draw the box of @data and read its keys until it ends.
 */
static void e_opt_run_work(void *data)
{
   EOptRun *run = (EOptRun *)data;

   wpe_test_ctx_enter(run->kind, run->o->name);
   run->ret = e_opt_kst_run(run->o, run->refuse);
   e_opt_unscroll(run->o);
   wpe_test_ctx_leave();
}

/**
 * e_opt_say_not_shown - Tell him a box was kept from opening over his typing.
 * @o: the box.
 *
 * What the user gets: between two keys, the title of the box and what to do to
 * see it.
 */
static void e_opt_say_not_shown(const W_OPTSTR *o)
{
   const char *title = o->name && o->name[0] ? o->name : E_OPT_NAMELESS;
   char words[WPE_PAINT_NOTICE_TEXT];

   wpe_ui_trace("question not asked %s", title);
   (void)WPE_FMT_SHOWN(words, "\"%s\" was not shown: the editor was busy. Do it again.", title);
   (void)wpe_paint_notice_keep(words, E_NOTICE_OK_BOX);
}

/**
 * e_opt_kst_as - Run the box @o; its keys are read for @kind.
 * Return: what the run gave, E_OPT_NOT_ANSWERED when the box was not drawn.
 * A dialog's callers get it through e_opt_dialog_answer, as Esc.
 *
 * A box opens from the user's own key or at the key loop's turn (the screen's
 * key gate).  Asked for by a background job it is not shown, so it never takes
 * the keys he is typing, and a notice says so.
 */
static int e_opt_kst_as(W_OPTSTR *o, WpeTestCtx kind)
{
   EOptRun run = { o, kind, 0, E_OPT_NOT_ANSWERED };

   if (kind == WPE_TEST_CTX_DIALOG)
      run.refuse = e_opt_dialog_refused_by_test();
   if (wpe_paint_key_work(e_opt_run_work, &run, o->name) == WPE_KEY_WORK_REFUSED)
      e_opt_say_not_shown(o);
   return(run.ret);
}

/**
 * e_opt_take_print_cmd - The print command the user set in Options.
 * @cn: the editor; @text: the field's text.
 *
 * A command he typed there is his own: printing does not ask about it.  A
 * field he left alone is not typed, and neither is one so long that he saw
 * only a part of it: printing asks about it, with the whole of it shown.
 */
static void e_opt_take_print_cmd(ECNT *cn, const char *text)
{
 int typed = cn->print_cmd && strlen(cn->print_cmd) <= E_OPT_PRINT_SEEN_MAX &&
             strcmp(cn->print_cmd, text) != 0;

 if (cn->print_cmd)
  WpeFree(cn->print_cmd);
 cn->print_cmd = WpeStrdup(text);
 if (typed)
  e_startcmd_typed(e_opt_folder_dir, WPE_STARTCMD_KEY_PRINT, text);
}

/**
 * e_opt_block_wordstar - Do Ctrl-K B and Ctrl-K K work as two independent
 * markers under the options @edopt?
 *
 * The selection mode wins over a WordStar bit left in a hand-edited options
 * file, so the editor never works in two block modes at once and the dialog
 * never shows them.  Every reader of the WordStar bit asks here.
 */
int e_opt_block_wordstar(int edopt)
{
 return((edopt & ED_BLOCK_WORDSTAR) && !(edopt & ED_BLOCK_SELECTION));
}

/**
 * wpe_block_mode - The block mode the editor options select.
 * @edopt: the editor's option word.
 *
 * The one reader of the block mode bits for the menus: the Block menu shows
 * Mark Word in the Selection mode, and the menu table asks here instead of
 * reading the bits.
 * Return: WPE_BLOCKS_SELECTION, WPE_BLOCKS_WORDSTAR or WPE_BLOCKS_ANCHOR.
 */
int wpe_block_mode(int edopt)
{
 if (edopt & ED_BLOCK_SELECTION)
  return(WPE_BLOCKS_SELECTION);
 if (e_opt_block_wordstar(edopt))
  return(WPE_BLOCKS_WORDSTAR);
 return(WPE_BLOCKS_ANCHOR);
}

/** e_opt_wordstar_ticked - Is the WordStar blocK box ticked when the dialog opens? */
static int e_opt_wordstar_ticked(int edopt)
{
 return(e_opt_block_wordstar(edopt));
}

/**
 * e_opt_block_mode_bits - The block mode the Editor-Options boxes ask for.
 * @before: the options the dialog opened on; @wordstar, @selection: the two
 * block boxes as they stand at Ok.
 *
 * The block mode has three levels (anchor, WordStar, selection) and the
 * dialog shows two boxes, so both can be ticked: the one the user ticked in
 * this dialog wins, and the other is cleared.  A user who ticks Selection
 * while WordStar is on gets Selection, and the other way round.
 * Return: ED_BLOCK_WORDSTAR, ED_BLOCK_SELECTION or 0 (anchor).
 */
static int e_opt_block_mode_bits(int before, int wordstar, int selection)
{
 if (wordstar && selection)
 {
  if (before & ED_BLOCK_SELECTION)
   return(ED_BLOCK_WORDSTAR);
  return(ED_BLOCK_SELECTION);
 }
 if (selection)
  return(ED_BLOCK_SELECTION);
 if (wordstar)
  return(ED_BLOCK_WORDSTAR);
 return(0);
}

/**
 * e_opt_keys_radio_preset - Let a change of the Keys radio bring its preset.
 * @before: the options the dialog opened on; @taken: what the boxes say at Ok.
 *
 * A user who switches the Keys radio gets the bits that style comes with
 * (e_keys_preset); one who also sets the selection, trim or last-line-break
 * box in the same dialog keeps exactly what he set.
 * Return: the options to keep.
 */
static int e_opt_keys_radio_preset(int before, int taken)
{
 int boxes = ED_BLOCK_SELECTION | ED_TRIM_AUTO_INDENT | ED_KEEP_FILE_ENDING;

 if (((before ^ taken) & ED_CUA_STYLE) == 0)
  return(taken);
 if (((before ^ taken) & boxes) != 0)
  return(taken);
 return(e_keys_preset(taken, (taken & ED_CUA_STYLE) != 0));
}

/**
 * e_opt_editor_changed - What the editor does once its options changed.
 * @f: the window the change came from; @before: the options it had.
 *
 * A change of the key style is the user's from now on and is saved; the
 * bars, the auto-indent flag of every window and the desk follow the new
 * options at once.  Nothing happens when the options are the same.
 */
static void e_opt_editor_changed(FENSTER *f, int before)
{
 int i;

 if (((before ^ f->ed->edopt) & E_KEYS_MODERN_BITS) != 0)
  e_keys_session_release();   /* what he sets here is his, and is saved */
 if (before == f->ed->edopt)
  return;
 e_switch_blst(f->ed);
#ifdef WPE_AI
 e_refresh_editor_bars(f->ed);   /* show/hide the "Alt-B AI" bar entry live */
#endif
 for (i = 0; i <= f->ed->mxedt; i++)
  if ((f->ed->edopt & ED_ALWAYS_AUTO_INDENT) ||
    ((f->ed->edopt & ED_SOURCE_AUTO_INDENT) && f->ed->f[i]->c_st))
   f->ed->f[i]->flg = 1;
  else
   f->ed->f[i]->flg = 0;
 e_repaint_desk(f);
}

/**
 * e_opt_tab_width_changed - Redraw the windows after a new Tabstops value.
 * @f: the window the change came from; @tab_before: the width it had.
 *
 * A tab is drawn as many columns as the Tabstops number says, so when the
 * user changes it in Options > Editor every open window must show its
 * indents at the new width at once, not only the lines edited afterwards.
 * Nothing happens when the number is the same.
 */
static void e_opt_tab_width_changed(FENSTER *f, int tab_before)
{
 if (tab_before != f->ed->tabn)
  e_repaint_desk(f);
}

/**
 * e_opt_store_numbers - Take the five numbers of Options > Editor into the editor.
 * @cn: the editor's state; @o: the box the user closed with Ok.
 *
 * A number field is left only with a value of its range, so the owner takes
 * each one; a refusal here would mean the box and the owner disagree about a
 * range, and says so instead of leaving the editor on a stale number.
 */
static void e_opt_store_numbers(ECNT *cn, W_OPTSTR *o)
{
 static const WpeNumberKind kinds[] = {
  WPE_NUM_MAXCOL, WPE_NUM_TAB, WPE_NUM_MAXCHG, WPE_NUM_NUMUNDO, WPE_NUM_AUTOINDENT
 };
 int i;

 for (i = 0; i < (int)(sizeof kinds / sizeof kinds[0]); i++)
  if (e_number_store(cn, WPE_NUM(kinds[i]), o->nstr[i]->num) != 0)
   e_error("A number is outside its range", 0, cn->fb);
}

int e_edt_options(FENSTER *f)
{
 int ret, edopt = f->ed->edopt, tab_before = f->ed->tabn;
 W_OPTSTR *o = e_init_opt_kst(f);

 if (!o) return(-1);
 o->xa = 15;  o->ya = 3;  o->xe = 64;  o->ye = 22;
 o->bgsw = AltO;
 o->name = "Editor-Options";
 o->crsw = AltO;
 e_add_txtstr(3, 2, "Display:", o);
 e_add_txtstr(25, 2, "Autosave:", o);
 e_add_txtstr(25, 6, "Keys:", o);
 e_add_txtstr(25, 10, "Auto-Indent:", o);
 e_add_txtstr(3, 5, "Tile:", o);
 e_add_numstr(3, 8, 18, 8, WPE_NUM(WPE_NUM_MAXCOL), 0, AltM, "Max. Columns:", f->ed->maxcol, o);
 e_add_numstr(3, 9, 20, 9, WPE_NUM(WPE_NUM_TAB), 0, AltT, "Tabstops:", f->ed->tabn, o);
 e_add_numstr(3, 10, 19, 10, WPE_NUM(WPE_NUM_MAXCHG), 2, AltX, "MaX. Changes:", f->ed->maxchg, o);
 e_add_numstr(3, 11, 20, 11, WPE_NUM(WPE_NUM_NUMUNDO), 0, AltN, "Num. Undo:", f->ed->numundo, o);
 e_add_numstr(3, 12, 20, 12, WPE_NUM(WPE_NUM_AUTOINDENT), 5, AltI, "Auto Ind. Col.:", f->ed->autoindent, o);
 e_add_sswstr(4, 3, 0, AltS, f->ed->edopt & ED_SHOW_ENDMARKS ? 1 : 0, "Show Endmark  ", o);
 e_add_sswstr(26, 3, 1, AltP, f->ed->autosv & 1, "OPtions         ", o);
 e_add_sswstr(26, 4, 1, AltH, f->ed->autosv & 2 ? 1 : 0, "CHanges         ", o);
 e_add_sswstr(4, 6, 2, AltD, f->ed->edopt & ED_OLD_TILE_METHOD ? 1 : 0, "OlD Style     ", o);
 e_add_sswstr(4, 4, 13, AltK, e_opt_wordstar_ticked(f->ed->edopt), "WordStar blocK", o);
 /* The AI assistant on/off + backend/model/policy now live in Options -> AI. */
 e_add_sswstr(4, 7, 3, AltE, f->ed->edopt & ED_BLOCK_SELECTION ? 1 : 0, "SelEction blocK", o);
 e_add_sswstr(4, 13, 5, AltA, f->ed->edopt & ED_TRIM_AUTO_INDENT ? 1 : 0, "Trim Auto-indent", o);
 e_add_sswstr(4, 16, 5, AltF, f->ed->edopt & ED_KEEP_FILE_ENDING ? 1 : 0, "Keep Final newline", o);
 e_add_pswstr(0, 26, 7, 3, AltL, 0, "BorLand-Style    ", o);
 e_add_pswstr(0, 26, 8, 12, AltC, f->ed->edopt & ED_CUA_STYLE, "Modern (VS Code) ", o);
 e_add_pswstr(1, 26, 11, 3, AltY, 0, "OnlY Source-Text", o);
 e_add_pswstr(1, 26, 12, 2, AltW, 0, "AlWays          ", o);
 e_add_pswstr(1, 26, 13, 2, AltV,
   (f->ed->edopt & ED_ALWAYS_AUTO_INDENT ? 1 : f->ed->edopt & ED_SOURCE_AUTO_INDENT ? 0 : 2),
   "NeVer           ", o);
 e_add_wrstr(3, 14, 3, 15, 44, E_SETTING_FIELD_ROOM, 1, AltR, "PRint Command:",
   f->ed->print_cmd, NULL, o);
 e_add_bttstr(12, 17, 1, AltO, " Ok ", NULL, o);
 e_add_bttstr(31, 17, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret != WPE_ESC)
 {
  f->ed->autosv = o->sstr[1]->num + (o->sstr[2]->num << 1);
  e_opt_store_numbers(f->ed, o);
  f->ed->edopt = ((f->ed->edopt & ~ED_EDITOR_OPTIONS) | o->pstr[0]->num) |
    (o->pstr[1]->num == 0 ? ED_SOURCE_AUTO_INDENT : 0) |
    (o->pstr[1]->num == 1 ? ED_ALWAYS_AUTO_INDENT : 0) |
    (o->sstr[3]->num ? ED_OLD_TILE_METHOD : 0) |
    (o->sstr[0]->num ? ED_SHOW_ENDMARKS : 0) |
    e_opt_block_mode_bits(edopt, o->sstr[4]->num, o->sstr[5]->num) |
    (o->sstr[6]->num ? ED_TRIM_AUTO_INDENT : 0) |
    (o->sstr[7]->num ? ED_KEEP_FILE_ENDING : 0);
  f->ed->edopt = e_opt_keys_radio_preset(edopt, f->ed->edopt);
  e_opt_take_print_cmd(f->ed, o->wstr[0]->txt);
  e_opt_editor_changed(f, edopt);
  e_opt_tab_width_changed(f, tab_before);
 }
 freeostr(o);
 return(0);
}

/**
 * e_opt_set_editor_bits - Change the editor options from a command, as the
 * Editor-Options box would at Ok.
 * @f: the window the command came from; @edopt: the options to have now.
 *
 * Used by the commands that switch the key style or the block mode by name
 * (the palette's Options: Keys and Blocks entries), so they do what the
 * dialog does and nothing more.
 */
static void e_opt_set_editor_bits(FENSTER *f, int edopt)
{
 int before = f->ed->edopt;

 f->ed->edopt = edopt;
 e_opt_editor_changed(f, before);
}

/**
 * e_keys_use_modern - Options: Keys: Modern.  The VS Code keys, with the
 * selection, trim and last-line-break options they come with.
 * @f: the window the command came from.
 * Return: 0.
 */
int e_keys_use_modern(FENSTER *f)
{
 e_opt_set_editor_bits(f, e_keys_preset(f->ed->edopt, 1));
 return(0);
}

/**
 * e_keys_use_borland - Options: Keys: Borland.  The Turbo C keys, with the
 * anchor block marks they come with (a WordStar choice is kept).
 * @f: the window the command came from.
 * Return: 0.
 */
int e_keys_use_borland(FENSTER *f)
{
 e_opt_set_editor_bits(f, e_keys_preset(f->ed->edopt, 0));
 return(0);
}

/**
 * e_blocks_use - Change how a block is marked, whatever the key style.
 * @f: the window the command came from; @mode_bits: ED_BLOCK_SELECTION,
 * ED_BLOCK_WORDSTAR or 0 for the anchor marks.
 */
static int e_blocks_use(FENSTER *f, int mode_bits)
{
 int edopt = f->ed->edopt & ~(ED_BLOCK_SELECTION | ED_BLOCK_WORDSTAR);

 e_opt_set_editor_bits(f, edopt | mode_bits);
 return(0);
}

/** e_blocks_use_selection - Options: Blocks: Selection.  A block follows the Shift keys and typing replaces it. */
int e_blocks_use_selection(FENSTER *f)
{
 return(e_blocks_use(f, ED_BLOCK_SELECTION));
}

/** e_blocks_use_anchor - Options: Blocks: Anchor.  Ctrl-K B and K mark a block. */
int e_blocks_use_anchor(FENSTER *f)
{
 return(e_blocks_use(f, 0));
}

/** e_blocks_use_wordstar - Options: Blocks: WordStar.  Ctrl-K B and K mark a block that stays after a move. */
int e_blocks_use_wordstar(FENSTER *f)
{
 return(e_blocks_use(f, ED_BLOCK_WORDSTAR));
}

#define E_HELP_KEY_WHAT "help.key"      /* the noun of a refusal; the key help is left empty and nothing is said */

int e_read_help_str()
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(E_HELP_KEY_WHAT);
 WpeReadOutcome o;
 FILE *fp;
 char str[128];
 int i, len;
 char *path = e_lib_file("help.key");

 for (i = 0; i < E_HLP_NUM; i++)
 {
  e_hlp_str[i] = MALLOC(sizeof(char));
  *e_hlp_str[i] = '\0';
 }
 fp = path ? wpe_read_stream_open(path, &ask, &o) : NULL;
 FREE(path);
 if (!fp)
  return(-1);
 for (i = 0; i < E_HLP_NUM && fgets(str, 128, fp); i++)
 {
  len = strlen(str);
  if (str[len-1] == '\n')
   str[--len] = '\0';
  e_hlp_str[i] = REALLOC(e_hlp_str[i], (len+1)*sizeof(char));
  strcpy(e_hlp_str[i], str);
 }
 fclose(fp);
 return(i == E_HLP_NUM ? 0 : -2);
}

