/* we_cmdpal.c                                            */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* The command palette, quick open and the key-codes view: three boxes that
   answer "where is that command", "open that file" and "what does my key
   send".  The commands and their search are we_commands.c (the menus flattened
   and ranked); this file is the box and what the choice runs.  Every key is
   read through wpe_paint_modal_getch, so what arrives behind the box is shown
   after it closes, as for every box. */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "edit.h"
#include "we_buffer.h"
#include "we_commands.h"
#include "we_fit.h"
#include "we_fmt.h"
#include "we_layout.h"
#include "we_paint.h"
#include "we_path.h"
#include "we_read.h"
#include "we_symwin.h"
#include "we_winkind.h"

/* The list shows this many rows under the input row. */
#define PALETTE_LIST_ROWS 10
/* The box's width, frame included, kept inside the screen. */
#define PALETTE_WIDTH 66
#define PALETTE_SCREEN_MARGIN 4
/* The box hangs from this row, like the other pickers. */
#define PALETTE_TOP_ROW 2
/* The frame's two rows and the input row. */
#define PALETTE_FIXED_ROWS 3
#define PALETTE_INPUT_MAX 160
/* The files quick open looks through: how many, how deep, how many folders. */
#define PALETTE_FILES_MAX 4000
#define PALETTE_FOLDERS_MAX 2000
#define PALETTE_DEPTH_MAX 8
#define PALETTE_FOLDER_WHAT "quick open folder"
#define PALETTE_UTF8_MAX 4
#define PALETTE_KEY_DEL 127
#define PALETTE_ASCII_FIRST 32

/* What a key did to the palette. */
#define PALETTE_GO_ON  0
#define PALETTE_CLOSED 1
#define PALETTE_CHOSEN 2

/* The palette's own state; the layout owner places and draws its box. */
typedef struct {
 FENSTER *f;
 int style;
 WpeMenuFacts facts;
 WpeCommand cmds[WPE_CMD_TABLE_SIZE];
 const char *cmd_texts[WPE_CMD_TABLE_SIZE];
 size_t ncmds;
 char **files;
 size_t nfiles;
 int files_loaded;
 int files_cut;                 /* the walk stopped at the cap: the list is partial */
 int files_unheard;             /* a folder did not answer: the list is without it */
 char *wins[MAXEDT + 1];
 int win_slot[MAXEDT + 1];
 size_t nwins;
 WpeSymbols *syms;              /* the front window's symbols, listed once for '@' */
 int syms_loaded;
 char input[PALETTE_INPUT_MAX];
 size_t len;
 int mode;
 const char *const *texts;     /* the candidates of the mode */
 size_t ntexts;
 size_t *order;                 /* the candidates that match, best first */
 size_t nmatch;
 int sel, top;
 int vis;
 WpeBox box;
} Palette;

/* ---- the files quick open looks through ---- */

/**
 * palette_skip_folder - Is this folder not worth looking through?
 * @name: the folder's name.
 *
 * Hidden folders (.git) and the usual dependency trees would bury the files
 * the user means.
 */
static int palette_skip_folder(const char *name)
{
 return(name[0] == '.' || strcmp(name, "node_modules") == 0);
}

/**
 * palette_join - A name under a folder, "dir/name" or just "name" at the top.
 */
static char *palette_join(const char *dir, const char *name)
{
 if (dir[0] == '\0')
  return(wpe_fmt_dup("%s", name));
 return(wpe_fmt_dup("%s/%s", dir, name));
}

/**
 * palette_depth - How many folders deep a path is.
 */
static int palette_depth(const char *path)
{
 int d = 0;

 for (; *path != '\0'; path++)
  if (*path == '/')
   d++;
 return(d);
}

/**
 * palette_file_cmp - Order paths shallow first, then by name.
 */
static int palette_file_cmp(const void *a, const void *b)
{
 const char *x = *(char *const *)a, *y = *(char *const *)b;
 int dx = palette_depth(x), dy = palette_depth(y);

 if (dx != dy)
  return(dx < dy ? -1 : 1);
 return(strcmp(x, y));
}

/**
 * palette_entry_kind - What kind of entry this is for the list.
 * @d: the open folder; @name: the entry.
 *
 * A link to a regular file counts as that file, so a file linked into the
 * project is found.  A link to a folder stays a link and is never entered.
 */
static mode_t palette_entry_kind(DIR *d, const char *name)
{
 mode_t kind = wpe_read_entry_kind(d, name);
 WpeSeen target;

 if (!S_ISLNK(kind))
  return(kind);
 if (wpe_read_entry_look_target(d, name, &target) == 0 && S_ISREG(wpe_seen_kind(&target)))
  return(S_IFREG);
 return(kind);
}

/**
 * palette_add_entry - Take one entry of a folder: a file is kept, a folder queued.
 * @p: the palette; @d: the open folder; @dir: its path; @name: the entry.
 * @folders, @nfolders: the queue of folders still to look through.
 */
static void palette_add_entry(Palette *p, DIR *d, const char *dir, const char *name,
                              char **folders, size_t *nfolders)
{
 mode_t kind = palette_entry_kind(d, name);
 char *path;

 if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))
  return;
 if (S_ISREG(kind) && name[0] != '.')
 {
  if (p->nfiles >= PALETTE_FILES_MAX)
  {
   p->files_cut = 1;
   return;
  }
  path = palette_join(dir, name);
  if (path != NULL)
   p->files[p->nfiles++] = path;
 }
 else if (S_ISDIR(kind) && !palette_skip_folder(name) && palette_depth(dir) < PALETTE_DEPTH_MAX)
 {
  if (*nfolders >= PALETTE_FOLDERS_MAX)
  {
   p->files_cut = 1;
   return;
  }
  path = palette_join(dir, name);
  if (path != NULL)
   folders[(*nfolders)++] = path;
 }
}

/**
 * palette_read_folder - Take every entry of one folder.
 * @p: the palette; @dir: the folder, "" for the current one.
 * @folders, @nfolders: the queue of folders still to look through.
 *
 * A folder that cannot be read is skipped without a word: the list is what
 * the user can reach.  One that does not answer is skipped too, and the box
 * says so: its files are there, only not now.  The top folder is the user's own;
 * a link met below it is a link, and is never entered.
 */
static void palette_read_folder(Palette *p, const char *dir, char **folders,
                                size_t *nfolders)
{
 WpeReadAsk top = WPE_READ_ASK_FOLDER(PALETTE_FOLDER_WHAT);
 WpeReadAsk below = WPE_READ_ASK_FOLDER_ENTRY(PALETTE_FOLDER_WHAT);
 WpeReadOutcome how;
 struct dirent *e;
 DIR *d = wpe_read_folder(dir[0] == '\0' ? "." : dir, dir[0] == '\0' ? &top : &below, &how);

 if (d == NULL)
  return;
 while (!p->files_cut && (e = readdir(d)) != NULL)
  palette_add_entry(p, d, dir, e->d_name, folders, nfolders);
 closedir(d);
}

/**
 * palette_load_files - Collect the files under the current folder, once.
 * @p: the palette.
 *
 * What the user gets: quick open finds a file anywhere in the project folder
 * by part of its name, without the File Manager's walk down folder by
 * folder.  Shallow files come first.
 */
static void palette_load_files(Palette *p)
{
 char **folders = calloc(PALETTE_FOLDERS_MAX + 1, sizeof *folders);
 size_t nfolders = 0, head = 0, i;
 unsigned long silent = wpe_read_silent_met();

 p->files_loaded = 1;
 p->files = calloc(PALETTE_FILES_MAX + 1, sizeof *p->files);
 if (folders == NULL || p->files == NULL)
 {
  free(folders);
  return;
 }
 palette_read_folder(p, "", folders, &nfolders);
 while (head < nfolders && !p->files_cut)
 {
  palette_read_folder(p, folders[head], folders, &nfolders);
  head++;
 }
 p->files_unheard = (wpe_read_silent_met() != silent);
 for (i = 0; i < nfolders; i++)
  free(folders[i]);
 free(folders);
 qsort(p->files, p->nfiles, sizeof *p->files, palette_file_cmp);
}

/* ---- the windows ---- */

/**
 * palette_load_windows - List the open windows, as the window list does.
 * @p: the palette.
 */
static void palette_load_windows(Palette *p)
{
 int i;

 for (i = 1; i <= p->f->ed->mxedt; i++)
 {
  char text[PALETTE_INPUT_MAX + 16];
  char *label;

  if (p->f->ed->f[i]->datnam && p->f->ed->f[i]->datnam[0])
   WPE_FMT_SHOWN(text, "%d %s", i, p->f->ed->f[i]->datnam);
  else
   WPE_FMT_SHOWN(text, "%d (untitled)", i);
  label = strdup(text);
  if (label == NULL)
   continue;
  p->wins[p->nwins] = label;
  p->win_slot[p->nwins] = p->f->ed->edt[i];
  p->nwins++;
 }
}

/* ---- the symbols of the front window ---- */

/**
 * palette_load_symbols - List the symbols of the window on top, once.
 * @p: the palette.
 *
 * What the user gets: '@' shows the file's definitions at once, from the text
 * in the window as it stands (saved or not), with no language server.  A
 * window that holds no text leaves the list unset, and the box says so.
 */
static void palette_load_symbols(Palette *p)
{
 p->syms_loaded = 1;
 p->syms = wpe_symbols_open(e_window_top(p->f->ed));
 if (p->syms != NULL)
  wpe_ui_trace("palette symbols: %d listed%s", (int)wpe_symbols_count(p->syms),
               wpe_symbols_cut(p->syms) ? " (cut)" : "");
 else
  wpe_ui_trace("palette symbols: no text window in front");
}

/* ---- the candidates and the matches ---- */

/**
 * palette_query - The words the matches are ranked against.
 * @p: the palette; @query, @n: out.
 *
 * What follows the mode's prefix; for files, without a ":line" the user
 * added, so "a.c:12" still finds a.c.
 */
static void palette_query(const Palette *p, char *query, size_t n)
{
 const char *rest;
 int line, col;

 wpe_palette_mode(p->input, &rest);
 if (p->mode == WPE_PALETTE_FILES)
  wpe_place_split(rest, query, n, &line, &col);
 else
  wpe_fmt_shown(query, n, "%s", rest);
}

/**
 * palette_choose_candidates - Which list the typed prefix searches.
 * @p: the palette, its mode set.
 */
static void palette_choose_candidates(Palette *p)
{
 p->texts = NULL;
 p->ntexts = 0;
 if (p->mode == WPE_PALETTE_COMMANDS)
 {
  p->texts = p->cmd_texts;
  p->ntexts = p->ncmds;
 }
 else if (p->mode == WPE_PALETTE_FILES)
 {
  if (!p->files_loaded)
   palette_load_files(p);
  p->texts = (const char *const *)p->files;
  p->ntexts = p->nfiles;
 }
 else if (p->mode == WPE_PALETTE_WINDOWS)
 {
  p->texts = (const char *const *)p->wins;
  p->ntexts = p->nwins;
 }
 else if (p->mode == WPE_PALETTE_SYMBOLS)
 {
  if (!p->syms_loaded)
   palette_load_symbols(p);
  if (p->syms != NULL)
  {
   p->texts = wpe_symbols_names(p->syms);
   p->ntexts = wpe_symbols_count(p->syms);
  }
 }
}

/**
 * palette_refilter - Rank the candidates against what is typed now.
 * @p: the palette.
 *
 * Called after each key that changes the text, so the list is always what
 * the box shows; the selection goes back to the best match.
 */
static void palette_refilter(Palette *p)
{
 char query[PALETTE_INPUT_MAX];
 const char *rest;

 p->mode = wpe_palette_mode(p->input, &rest);
 palette_choose_candidates(p);
 palette_query(p, query, sizeof query);
 p->nmatch = 0;
 if (p->texts != NULL && p->ntexts > 0)
  p->nmatch = wpe_fuzzy_rank(query, p->texts, p->ntexts, p->order);
 p->sel = 0;
 p->top = 0;
}

/* ---- the box ---- */

/**
 * palette_title - The box's title for the mode.
 */
static const char *palette_title(const Palette *p)
{
 if (p->mode == WPE_PALETTE_COMMANDS)
  return("Command palette");
 if (p->mode == WPE_PALETTE_LINE)
  return("Go to line");
 if (p->mode == WPE_PALETTE_WINDOWS)
  return("Windows");
 if (p->mode == WPE_PALETTE_SYMBOLS)
 {
  if (p->syms != NULL && wpe_symbols_cut(p->syms))
   return("Symbols (list cut)");
  return("Symbols");
 }
 if (p->files_unheard && p->files_cut)
  return("Quick open: list cut, folder not answering");
 if (p->files_unheard)
  return("Quick open: folder not answering, left out");
 if (p->files_cut)
  return("Quick open (list cut)");
 return("Quick open");
}

/* The legend names the four modes in this order, then the keys.  When the box
   is too narrow for all of it, modes are left out from the right. */
#define PALETTE_LEGEND_MODES 4
#define PALETTE_LEGEND_GAP "  "
#define PALETTE_LEGEND_KEYS_FORMAT "Enter  %s"
/* e_pr_str draws one blank before and one after the text it is given. */
#define PALETTE_LEGEND_BLANK 1
#define PALETTE_HINT_MAX 96
#define CANCEL_KEY_FALLBACK "Cancel"

/**
 * cmdpal_cancel_key_name - The name of the key that cancels a box, as the key
 * table has it for the style in use.
 * @style: WPE_STYLE_*.
 *
 * What the user gets: the legend names the key the editor really binds to
 * cancel, so it cannot promise a key the table does not give.
 */
static const char *cmdpal_cancel_key_name(int style)
{
 const char *name = wpe_binding_key_name(WPE_ACT_ESCAPE, style);

 if (name == NULL)
  return(CANCEL_KEY_FALLBACK);
 return(name);
}

/**
 * cmdpal_is_cancel_key - Is this key the one the style binds to cancel?
 * @c: a key code; @style: WPE_STYLE_*.
 */
static int cmdpal_is_cancel_key(int c, int style)
{
 return(wpe_binding_action(c, style, WPE_CTX_WINDOW) == WPE_ACT_ESCAPE);
}

/**
 * palette_legend_add - Append a text to the legend being built.
 * @out, @n: the legend and its room; @text: what to add.
 */
static void palette_legend_add(char *out, size_t n, const char *text)
{
 size_t used = strlen(out);

 if (used < n)
  wpe_fmt_shown(out + used, n - used, "%s", text);
}

/**
 * palette_legend_build - The legend with the first @modes modes and the keys.
 * @p: the palette; @modes: how many modes to name; @out, @n: out.
 */
static void palette_legend_build(const Palette *p, int modes, char *out, size_t n)
{
 static const char *const names[PALETTE_LEGEND_MODES] = {
  "> commands", "@ symbols", ": line", "# windows"
 };
 char keys[PALETTE_HINT_MAX];
 int i;

 out[0] = '\0';
 for (i = 0; i < modes; i++)
 {
  palette_legend_add(out, n, names[i]);
  palette_legend_add(out, n, PALETTE_LEGEND_GAP);
 }
 WPE_FMT_SHOWN(keys, PALETTE_LEGEND_KEYS_FORMAT,
                cmdpal_cancel_key_name(p->style));
 palette_legend_add(out, n, keys);
}

/**
 * palette_legend - The line along the palette's bottom edge.
 * @p: the palette; @width: the cells between the box's two corners;
 * @out, @n: out, empty when nothing fits.
 *
 * What the user gets: the legend names every mode when the box is wide, and
 * on a narrow screen drops modes from the right, then the legend itself,
 * rather than writing over the frame.  The blank on each side that the
 * drawing adds counts as part of the legend.
 */
static void palette_legend(const Palette *p, int width, char *out, size_t n)
{
 int modes;

 for (modes = PALETTE_LEGEND_MODES; modes >= 0; modes--)
 {
  palette_legend_build(p, modes, out, n);
  if (wpe_fit_cells(out) + 2 * PALETTE_LEGEND_BLANK <= width)
   return;
 }
 out[0] = '\0';
}

/**
 * palette_legend_x - The cell the legend's text starts at.
 * @box: the palette's box; @len: the legend's cells.
 *
 * Centred along the bottom edge, and kept so that the text and the blank on
 * each side lie between the two corners.
 */
static int palette_legend_x(const WpeBox *box, int len)
{
 int lo = box->at.bx_left + 1 + PALETTE_LEGEND_BLANK;
 int hi = box->at.bx_right - PALETTE_LEGEND_BLANK - len;
 int hx = box->at.bx_left + (box->at.bx_right - box->at.bx_left - len) / 2;

 if (hx > hi)
  hx = hi;
 if (hx < lo)
  hx = lo;
 return(hx);
}

/**
 * palette_refresh - Say what size and place the palette wants on this screen.
 * @box: the palette's box.
 *
 * The width follows the screen, so after a resize the owner centres the same
 * box at the new size.
 */
static void palette_refresh(WpeBox *box)
{
 int w = PALETTE_WIDTH;

 if (w > MAXSCOL - PALETTE_SCREEN_MARGIN)
  w = MAXSCOL - PALETTE_SCREEN_MARGIN;
 box->place.anchor = WPE_BOX_TOP_CENTRED;
 box->place.y_hint = PALETTE_TOP_ROW;
 box->place.w = w;
 box->place.h = PALETTE_LIST_ROWS + PALETTE_FIXED_ROWS;
}

/**
 * palette_keep_selection_shown - Scroll the list so the selection is in view.
 */
static void palette_keep_selection_shown(Palette *p)
{
 if (p->sel < p->top)
  p->top = p->sel;
 if (p->sel >= p->top + p->vis)
  p->top = p->sel - p->vis + 1;
 if (p->top < 0)
  p->top = 0;
}

/**
 * palette_row_label - The words of one match, as drawn on the left.
 * @p: the palette; @i: the match's place in p->order.
 */
static const char *palette_row_label(const Palette *p, size_t i)
{
 return(p->texts[p->order[i]]);
}

/**
 * palette_symbol_note - What a symbol's row says on the right: its kind and
 * the line it is on, "function  12".
 * @p: the palette, its symbols listed; @i: the match; @note, @n: out.
 */
static void palette_symbol_note(const Palette *p, size_t i, char *note, size_t n)
{
 const WpeSymbol *sym = wpe_symbols_at(p->syms, p->order[i]);

 if (sym != NULL)
  wpe_fmt_shown(note, n, "%s  %d", sym->kind, sym->line + 1);
}

/**
 * palette_row_key - The keys of one match, as drawn on the right.
 * @p: the palette; @i: the match; @key, @n: out, empty when it has none.
 *
 * A command shows the key of the style in use beside it, so the user learns
 * the key by finding the command.  A symbol shows what it is and where.
 */
static void palette_row_key(const Palette *p, size_t i, char *key, size_t n)
{
 key[0] = '\0';
 if (p->mode == WPE_PALETTE_COMMANDS)
  wpe_command_key(&p->cmds[p->order[i]], &p->facts, key, n);
 else if (p->mode == WPE_PALETTE_SYMBOLS && p->syms != NULL)
  palette_symbol_note(p, i, key, n);
}

/* A text the palette draws keeps one blank before it and one after. */
#define PALETTE_EDGE_BLANKS 2

/**
 * palette_tail_start - Where to start a text so its end shows in a cell count.
 * @s: UTF-8 text; @cols: the cells it may take.
 *
 * What the user gets: a long input scrolls, so the character being typed and
 * the cursor mark are always in the box.  The tail is measured and stepped by
 * the rule the drawer draws with, so the byte it gives starts a character and
 * the cells it counts are the cells the box shows: a letter's accents scroll
 * with their letter and take no cell of their own.
 */
static int palette_tail_start(const char *s, int cols)
{
 int pos = 0, len = (int)strlen(s);

 while (pos < len && wpe_fit_cells(s + pos) > cols)
 {
  WpeShownUnit unit = wpe_shown_cluster((const unsigned char *)s + pos,
                                        WPE_SHOWN_UNIT_READ);

  pos += unit.bytes;
 }
 return(pos);
}

/**
 * palette_draw_row - Draw one row of the list.
 * @p: the palette; @i: which match; @y: the screen row; @left, @width: the
 *   cells the row may use.
 *
 * The row is drawn by the owner of a field's text, so a name takes the cells
 * its letters take: an accent is drawn on its letter and takes no cell of its
 * own, a wide letter keeps its two cells and a control byte is ^X, here as in
 * every other field of the editor.
 */
static void palette_draw_row(Palette *p, size_t i, int y, int left, int width)
{
 char key[WPE_CMD_KEY_MAX];
 int keycols, label_width;
 int attr = p->f->fb->nt.fb;

 if ((int)i == p->sel)
  attr = p->f->fb->fz.fb;
 palette_row_key(p, i, key, sizeof key);
 keycols = wpe_fit_cells(key);
 if (keycols > 0 && keycols + PALETTE_EDGE_BLANKS < width)
 {
  label_width = width - keycols - PALETTE_EDGE_BLANKS;
  e_schr_nchar((char *)palette_row_label(p, i), left, y, 0, label_width, attr);
  e_schr_nchar(key, left + label_width, y, 0, keycols + PALETTE_EDGE_BLANKS, attr);
 }
 else
  e_schr_nchar((char *)palette_row_label(p, i), left, y, 0, width, attr);
}

/**
 * palette_symbols_hint - The line shown when '@' has no rows.
 * @p: the palette, in symbols mode.
 *
 * Says why the list is empty: no text window, a kind of file the editor
 * lists nothing for, a file with no definitions, or a filter that matches
 * none of them.
 */
static const char *palette_symbols_hint(const Palette *p)
{
 if (p->syms == NULL)
  return(" No text window in front");
 if (p->ntexts == 0 && wpe_symbols_unlisted(p->syms))
  return(" The editor finds no definitions in this kind of file");
 if (p->ntexts == 0)
  return(" No definitions found in this file");
 return(" Nothing matches");
}

/**
 * palette_hint_for - The line shown in place of a list that has no rows.
 * @p: the palette.
 */
static const char *palette_hint_for(const Palette *p)
{
 if (p->mode == WPE_PALETTE_LINE)
  return(" Type a line number, Enter goes there");
 if (p->mode == WPE_PALETTE_SYMBOLS)
  return(palette_symbols_hint(p));
 if (p->ntexts == 0 && p->mode == WPE_PALETTE_FILES)
  return(" No files under this folder");
 return(" Nothing matches");
}

/**
 * palette_draw - Draw the palette: frame, the input, the matches, the legend.
 * @box: the palette's box, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn palette_draw(WpeBox *box)
{
 Palette *p = box->self;
 int left = box->at.bx_left + 1, width = box->at.bx_right - box->at.bx_left - 1;
 int j, hint_len, hx;
 char input[PALETTE_INPUT_MAX + 4];
 char legend[PALETTE_HINT_MAX];

 p->vis = box->at.bx_bottom - box->at.bx_top - PALETTE_FIXED_ROWS + 1;
 if (p->vis < 1)
  p->vis = 1;
 palette_keep_selection_shown(p);
 if (wpe_box_frame(box, palette_title(p), p->f->fb->nr.fb, p->f->fb->nt.fb,
                   p->f->fb->ne.fb) != 0)
  return(WPE_BOX_NO_MEMORY);
 WPE_FMT_SHOWN(input, "%s_", p->input);
 e_schr_nchar(input, left, box->at.bx_top + 1,
              palette_tail_start(input, width - PALETTE_EDGE_BLANKS), width,
              p->f->fb->nt.fb);
 for (j = 0; j < p->vis && (size_t)(p->top + j) < p->nmatch; j++)
  palette_draw_row(p, (size_t)(p->top + j), box->at.bx_top + 2 + j, left, width);
 if (p->nmatch == 0)
  e_schr_nchar((char *)palette_hint_for(p), left, box->at.bx_top + 2, 0, width,
               p->f->fb->nt.fb);
 palette_legend(p, width, legend, sizeof legend);
 hint_len = wpe_fit_cells(legend);
 hx = palette_legend_x(box, hint_len);
 if (hint_len > 0)
  e_pr_str(hx, box->at.bx_bottom, legend, p->f->fb->nr.fb, 0, 0, 0, 0);
 e_refresh();
 return(WPE_BOX_DRAWN);
}

/**
 * palette_close_box - Take the palette off the screen and put back what it covered.
 */
static void palette_close_box(Palette *p)
{
 if (p->box.pic == NULL)
  return;
 e_close_view((PIC *)p->box.pic, 1);
 p->box.pic = NULL;
}

/**
 * palette_paint - Show the palette as it stands now.
 * @p: the palette, after a key.
 */
static void palette_paint(Palette *p)
{
 palette_close_box(p);
 if (wpe_box_replace(&p->box) != WPE_BOX_DRAWN)
  wpe_ui_trace("palette: no memory for its background");
}

/* ---- keys ---- */

/**
 * palette_append_codepoint - Add the character the user typed to the input.
 * @p: the palette; @c: a character, ASCII or a code point above 255.
 */
static void palette_append_codepoint(Palette *p, int c)
{
 unsigned char utf8[PALETTE_UTF8_MAX + 1];
 size_t n = (size_t)wpe_codepoint_utf8(c, utf8);

 if (p->len + n >= sizeof p->input)
  return;
 memcpy(p->input + p->len, utf8, n);
 p->len += n;
 p->input[p->len] = '\0';
}

/**
 * palette_delete_last - Take the last typed character off the input.
 * @p: the palette.  A character of several bytes goes whole.
 *
 * What the user gets: Backspace takes off the character the box drew, so an
 * accent typed after a letter goes first and a letter above ASCII goes whole,
 * never as the bytes it is written in.  Where a character starts is the
 * owner's answer (we_utf8.h), the same one the editor's own Backspace asks.
 */
static void palette_delete_last(Palette *p)
{
 if (p->len == 0)
  return;
 p->len = e_utf8_last_scalar((const unsigned char *)p->input, p->len, p->len);
 p->input[p->len] = '\0';
}

/**
 * palette_accept_top - Fill the input with the selected match (Tab).
 * @p: the palette.
 *
 * In commands the box keeps the '>' so the next key still searches commands.
 */
static void palette_accept_top(Palette *p)
{
 char prefix[2] = { '\0', '\0' };
 const char *rest;

 if (p->nmatch == 0 || p->texts == NULL)
  return;
 wpe_palette_mode(p->input, &rest);
 if (rest != p->input)
  prefix[0] = p->input[0];
 WPE_FMT_SHOWN(p->input, "%s%s", prefix, palette_row_label(p, (size_t)p->sel));
 p->len = strlen(p->input);
 palette_refilter(p);
}

/**
 * palette_move - Move the selection for an arrow or page key.
 * @p: the palette; @c: CUP, CDO, BUP or BDO.
 */
static void palette_move(Palette *p, int c)
{
 if (c == CUP)
  p->sel--;
 else if (c == CDO)
  p->sel++;
 else if (c == BUP)
  p->sel -= p->vis;
 else
  p->sel += p->vis;
 if (p->sel > (int)p->nmatch - 1)
  p->sel = (int)p->nmatch - 1;
 if (p->sel < 0)
  p->sel = 0;
}

/**
 * palette_is_text_key - Is this key a character to type into the input?
 * @c: the key the decoder gave.
 */
static int palette_is_text_key(int c)
{
 return(wpe_code_is_text(c));
}

/**
 * palette_key - Act on one key.
 * @p: the palette; @c: the key.
 * Return: PALETTE_GO_ON, PALETTE_CLOSED or PALETTE_CHOSEN.
 *
 * The query is a one-line input: of a terminal paste it takes the printable
 * characters, so a pasted name is searched and a pasted line end runs nothing.
 */
static int palette_key(Palette *p, int c)
{
 extern int g_bracketed_paste;      /* set while a terminal paste streams */

 if (g_bracketed_paste && c > 0 && c != WPE_RESIZE && e_pasted_control_byte(c))
  return(PALETTE_GO_ON);
 c = wpe_binding_fold(c, p->style, WPE_CTX_BOX);
 if (c == WPE_RESIZE || c == 0)
  return(PALETTE_GO_ON);
 if (cmdpal_is_cancel_key(c, p->style))
  return(PALETTE_CLOSED);
 if (c == WPE_CR || c == '\n')
  return(PALETTE_CHOSEN);
 if (c == CUP || c == CDO || c == BUP || c == BDO)
  palette_move(p, c);
 else if (c == WPE_TAB)
  palette_accept_top(p);
 else if (c == WPE_DC || c == PALETTE_KEY_DEL)
 {
  palette_delete_last(p);
  palette_refilter(p);
 }
 else if (palette_is_text_key(c))
 {
  palette_append_codepoint(p, c);
  palette_refilter(p);
 }
 return(PALETTE_GO_ON);
}

/* ---- what a choice runs ---- */

/**
 * palette_run_command - Run the command the user chose.
 * @p: the palette, closed.
 *
 * The same function the menu item runs, on the window that was on top, so a
 * command from the palette and from the menu cannot differ.
 */
static void palette_run_command(Palette *p)
{
 const WpeMenuRow *row = wpe_command_menu_row(&p->cmds[p->order[p->sel]]);
 FENSTER *top = p->f->ed->f[p->f->ed->mxedt];

 if (row->fkt != NULL)
  (*row->fkt)(top);
}

#define PALETTE_PLACE_REFUSED_TEXT " A line or column starts at 1"
#define PALETTE_TOO_LARGE_TEXT " That number is too large for a line"

/**
 * palette_say - Tell the user why a choice did nothing, now that the box is gone.
 * @p: the palette; @text: the sentence.
 */
static void palette_say(Palette *p, const char *text)
{
 e_message(0, (char *)text, p->f);
}

/**
 * palette_run_file - Open the file the user chose, at the place typed.
 * @p: the palette, closed.
 *
 * "src/a.c:12:4" opens at line 12, column 4.
 */
static void palette_run_file(Palette *p)
{
 const char *rest;
 char typed[PALETTE_INPUT_MAX];
 int line, col, how;
 char *path = p->files[p->order[p->sel]];
 FENSTER *opened;

 wpe_palette_mode(p->input, &rest);
 how = wpe_place_split(rest, typed, sizeof typed, &line, &col);
 if (how == WPE_PLACE_REFUSED)
 {
  palette_say(p, PALETTE_PLACE_REFUSED_TEXT);
  return;
 }
 if (how == WPE_PLACE_TOO_LARGE)
 {
  palette_say(p, PALETTE_TOO_LARGE_TEXT);
  return;
 }
 if (e_edit(p->f->ed, path) != 0)
  return;
 opened = p->f->ed->f[p->f->ed->mxedt];
 if (line > 0)
  e_goto_place(opened, line, col);
}

/**
 * palette_run_marker - Jump to the marker the user named.
 * @p: the palette, closed; @marker: 0 to 9.
 *
 * ":m3" is what Ctrl-O 3 does in the Borland style, for the Modern style that
 * has no Ctrl-O prefix.  A marker never set leaves the cursor where it is.
 */
static void palette_run_marker(Palette *p, int marker)
{
 FENSTER *top = e_action_text_window(p->f, NULL);

 if (top == NULL)
  return;
 e_buffer_marker_goto(e_window_text(top), marker);
 e_cursor(top, 1);
}

/**
 * palette_run_line - Go to the line number the user typed, or to the marker
 * it names (":m3").
 * @p: the palette, closed.
 *
 * A number the editor's own parser refuses (too large for a line, or not a
 * number) does not move the cursor; one too large says so.
 */
static void palette_run_line(Palette *p)
{
 const char *rest;
 int line, how, marker;

 wpe_palette_mode(p->input, &rest);
 marker = wpe_palette_marker(rest);
 if (marker >= 0)
 {
  palette_run_marker(p, marker);
  return;
 }
 how = wpe_number_parse(rest, WPE_NUM(WPE_NUM_LINE), &line);
 if (how == WPE_NUMBER_RANGE)
  palette_say(p, PALETTE_TOO_LARGE_TEXT);
 else if (how == WPE_NUMBER_OK && line > 0)
  e_goto_place(p->f->ed->f[p->f->ed->mxedt], line, 0);
}

/**
 * palette_run_symbol - Put the cursor on the symbol the user chose.
 * @p: the palette, closed, with a match selected.
 *
 * The cursor lands on the first letter of the name; the text is not touched.
 */
static void palette_run_symbol(Palette *p)
{
 if (p->syms == NULL)
  return;
 wpe_symbols_jump(p->syms, e_window_top(p->f->ed), p->order[p->sel]);
}

/**
 * palette_run_choice - Do what the user chose, now that the box is gone.
 * @p: the palette.
 */
static void palette_run_choice(Palette *p)
{
 if (p->mode == WPE_PALETTE_LINE)
 {
  palette_run_line(p);
  return;
 }
 if (p->nmatch == 0)
  return;
 if (p->mode == WPE_PALETTE_COMMANDS)
  palette_run_command(p);
 else if (p->mode == WPE_PALETTE_FILES)
  palette_run_file(p);
 else if (p->mode == WPE_PALETTE_WINDOWS)
  e_switch_window(p->win_slot[p->order[p->sel]], p->f);
 else if (p->mode == WPE_PALETTE_SYMBOLS)
  palette_run_symbol(p);
}

/* ---- opening ---- */

/**
 * palette_free - Give back what the palette held.
 */
static void palette_free(Palette *p)
{
 size_t i;

 for (i = 0; i < p->nfiles; i++)
  free(p->files[i]);
 free(p->files);
 for (i = 0; i < p->nwins; i++)
  free(p->wins[i]);
 wpe_symbols_close(p->syms);
 free(p->order);
 free(p);
}

/**
 * palette_new - Make a palette for the window @f, holding @start as typed.
 * @f: the window it was opened from; @start: the text the input starts with.
 * Return: the palette, NULL with no memory.
 */
static Palette *palette_new(FENSTER *f, const char *start)
{
 Palette *p = calloc(1, sizeof *p);
 size_t i;

 if (p == NULL)
  return(NULL);
 p->order = calloc(PALETTE_FILES_MAX + WPE_CMD_TABLE_SIZE + MAXEDT + 1, sizeof *p->order);
 if (p->order == NULL)
 {
  free(p);
  return(NULL);
 }
 p->f = f;
 p->style = wpe_binding_style(f->ed->edopt);
 p->facts = e_menu_facts(f);
 p->ncmds = wpe_commands_build(&p->facts, p->cmds, WPE_CMD_TABLE_SIZE, 1);
 for (i = 0; i < p->ncmds; i++)
  p->cmd_texts[i] = p->cmds[i].label;
 palette_load_windows(p);
 WPE_FMT_SHOWN(p->input, "%s", start);
 p->len = strlen(p->input);
 palette_refilter(p);
 return(p);
}

/**
 * palette_loop - Read keys until the user chooses or closes.
 * @p: the palette, its box open.
 * Return: PALETTE_CHOSEN or PALETTE_CLOSED.
 */
static int palette_loop(Palette *p)
{
 int how;

 fk_cursor(0);
 for (;;)
 {
  how = palette_key(p, wpe_paint_field_getch());
  if (how != PALETTE_GO_ON)
   break;
  palette_paint(p);
 }
 palette_close_box(p);
 wpe_box_close(&p->box);
 fk_cursor(1);
 e_cursor(p->f, 0);
 return(how);
}

/**
 * palette_open - Open the palette with some text already typed.
 * @f: the window it was asked from; @start: "" for quick open, ">" for commands.
 */
static int palette_open(FENSTER *f, const char *start)
{
 Palette *p = palette_new(f, start);

 if (p == NULL)
  return(0);
 p->box.what = "the command palette";
 p->box.self = p;
 p->box.refresh = palette_refresh;
 p->box.draw = palette_draw;
 if (wpe_box_open(&p->box) == WPE_BOX_DRAWN)
 {
  int how = palette_loop(p);

  wpe_ui_trace("palette closed: %s", how == PALETTE_CHOSEN ? "chosen" : "cancelled");
  if (how == PALETTE_CHOSEN)
   palette_run_choice(p);
 }
 palette_free(p);
 return(0);
}

/**
 * e_quick_open - Open a file of the folder by typing part of its name.
 * @f: the window it was asked from.
 *
 * What the user gets: Ctrl-P and a few letters of a name open the file, with
 * ":12" after it at that line.  A '>' first turns the same box into the
 * command palette, ':' into Go to line and '#' into the window list.
 */
int e_quick_open(FENSTER *f)
{
 return(palette_open(f, ""));
}

/**
 * e_palette_commands - Search every command by name and run it.
 * @f: the window it was asked from.
 *
 * What the user gets: each command of the menus, listed as "Menu: Item" with
 * the key the style in use gives it, so a command that has no key at hand is
 * found by its name and the key is learned on the way.
 */
int e_palette_commands(FENSTER *f)
{
 return(palette_open(f, ">"));
}

/**
 * e_palette_symbols - List the definitions of the file in front and go to one.
 * @f: the window it was asked from.
 *
 * What the user gets: the same box as Ctrl-P, already on '@': the functions,
 * types and macros of the file in the window, in file order, narrowed by the
 * letters typed, and Enter puts the cursor on the name.  It needs no language
 * server and never starts one.
 */
int e_palette_symbols(FENSTER *f)
{
 return(palette_open(f, "@"));
}

/* ---- the key-codes view ---- */

#define KEYCODES_WIDTH 64
#define KEYCODES_LINES 6
#define KEYCODES_CLICK_LINE (KEYCODES_LINES - 1)
#define KEYCODES_LINE_MAX 160
#define KEYCODES_HINT_FORMAT " q or %s closes "
#define KEYCODES_HINT_MAX 48

typedef struct {
 FENSTER *f;
 char line[KEYCODES_LINES][KEYCODES_LINE_MAX];
 WpeBox box;
} KeyCodes;

/**
 * keycodes_key_name - The name the key table gives a key code.
 * @code: a code a display decoded; @name, @n: out.
 *
 * A key the table does not name is shown as the character it types, or as
 * having no name.
 */
static void keycodes_key_name(int code, char *name, size_t n)
{
 size_t rows, i;
 const WpeBinding *t = wpe_binding_table(&rows);

 for (i = 0; i < rows; i++)
  if (t[i].name != NULL && code == t[i].code && t[i].code == t[i].code_last)
  {
   wpe_fmt_shown(name, n, "%s", t[i].name);
   return;
  }
 if (code == WPE_DC)
  wpe_fmt_shown(name, n, "Backspace");
 else if (code >= PALETTE_ASCII_FIRST && code < PALETTE_KEY_DEL)
  wpe_fmt_shown(name, n, "'%c'", code);
 else
  wpe_fmt_shown(name, n, "no name in the key table");
}

/**
 * keycodes_does - What the style in use does with a key code, and where.
 * @code: the code the display decoded; @style: WPE_STYLE_*; @out, @n: out.
 * @read_as: out, the code the editor reads it as (the same when it is not
 *   folded to another).
 *
 * The action is looked up on the folded key, the one the editor's readers
 * see, so Ctrl-H names Backspace's action.
 */
static void keycodes_does(int code, int style, char *out, size_t n, int *read_as)
{
 static const int contexts[] = {
  WPE_CTX_WINDOW, WPE_CTX_PROGRAM, WPE_CTX_DEBUG, WPE_CTX_EDIT, WPE_CTX_CURSOR
 };
 size_t i;

 *read_as = wpe_binding_fold(code, style, WPE_CTX_EDIT);
 for (i = 0; i < sizeof contexts / sizeof contexts[0]; i++)
 {
  int folded = wpe_binding_fold(code, style, contexts[i]);
  WpeAction a = wpe_binding_action(folded, style, contexts[i]);

  if (a != WPE_ACT_NONE)
  {
   *read_as = folded;
   wpe_fmt_shown(out, n, "%s (%s)", wpe_action_name(a), wpe_context_name(contexts[i]));
   return;
  }
 }
 if (*read_as == WPE_DC)
  wpe_fmt_shown(out, n, "Backspace (deletes left)");
 else
  wpe_fmt_shown(out, n, "nothing bound; the key is typed or ignored");
}

/**
 * keycodes_note - Write the lines that describe the key that arrived.
 * @k: the view; @code: the key the display decoded.
 *
 * The raw bytes come from the display's keyboard reader, never from a second
 * read of the keyboard, so what is shown is what the editor was given.
 */
static void keycodes_note(KeyCodes *k, int code)
{
 WpeKeyFacts facts;
 char name[64], raw_name[64], does[96];
 int style = wpe_binding_style(k->f->ed->edopt);
 int read_as;

 (*e_u_key_facts)(&facts);
 keycodes_does(code, style, does, sizeof does, &read_as);
 keycodes_key_name(read_as, name, sizeof name);
 WPE_FMT_SHOWN(k->line[0], "Sent:     %s",
                facts.raw[0] ? facts.raw : "(this display reports no raw key)");
 if (read_as != code)
 {
  keycodes_key_name(code, raw_name, sizeof raw_name);
  WPE_FMT_SHOWN(k->line[1], "Code:     %d (0x%x)  %s (%s is read as it)",
                 wpe_key_number(code), (unsigned)wpe_key_number(code), name,
                 raw_name);
 }
 else
  WPE_FMT_SHOWN(k->line[1], "Code:     %d (0x%x)  %s", wpe_key_number(code),
                 (unsigned)wpe_key_number(code), name);
 WPE_FMT_SHOWN(k->line[2], "Does:     %s", does);
 WPE_FMT_SHOWN(k->line[3], "Style:    %s",
                style == WPE_STYLE_MODERN ? "Modern" : "Borland");
 WPE_FMT_SHOWN(k->line[4], "Protocol: %s",
                facts.protocol[0] ? facts.protocol : "unknown");
 wpe_ui_trace("key codes: sent [%s] code %d does [%s]", facts.raw,
              wpe_key_number(code), does);
}

/**
 * keycodes_refresh - Say what size the key-codes box wants on this screen.
 */
static void keycodes_refresh(WpeBox *box)
{
 int w = KEYCODES_WIDTH;

 if (w > MAXSCOL - PALETTE_SCREEN_MARGIN)
  w = MAXSCOL - PALETTE_SCREEN_MARGIN;
 box->place.anchor = WPE_BOX_CENTRED_SCREEN;
 box->place.w = w;
 box->place.h = KEYCODES_LINES + 2;
}

/**
 * keycodes_draw - Draw the key-codes box: the lines about the last key.
 * @box: the box, placed by the owner.
 */
static WpeBoxDrawn keycodes_draw(WpeBox *box)
{
 KeyCodes *k = box->self;
 int i, width = box->at.bx_right - box->at.bx_left - 1;
 char legend[KEYCODES_HINT_MAX];
 int hx;

 WPE_FMT_SHOWN(legend, KEYCODES_HINT_FORMAT,
               cmdpal_cancel_key_name(wpe_binding_style(k->f->ed->edopt)));
 hx = box->at.bx_left + (box->at.bx_right - box->at.bx_left - wpe_fit_cells(legend)) / 2;
 if (wpe_box_frame(box, "Key codes", k->f->fb->nr.fb, k->f->fb->nt.fb,
                   k->f->fb->ne.fb) != 0)
  return(WPE_BOX_NO_MEMORY);
 for (i = 0; i < KEYCODES_LINES; i++)
 {
  char shown[WPE_FIT_SIZE(KEYCODES_WIDTH)];

  /* A line the box is too narrow for is cut with the fit owner's mark, not at the edge as if it ended there. */
  (void)wpe_fit_start(shown, sizeof shown, k->line[i], width);
  e_schr_nchar(shown, box->at.bx_left + 1, box->at.bx_top + 1 + i, 0, width, k->f->fb->nt.fb);
 }
 e_pr_str(hx, box->at.bx_bottom, legend, k->f->fb->nr.fb, 0, 0, 0, 0);
 e_refresh();
 return(WPE_BOX_DRAWN);
}

/**
 * keycodes_closes - Does this key close the view?
 * @k: the view; @c: the key as the display decoded it.
 */
static int keycodes_closes(const KeyCodes *k, int c)
{
 if (c == 'q' || c == 'Q')
  return(1);
 return(cmdpal_is_cancel_key(c, wpe_binding_style(k->f->ed->edopt)));
}

/**
 * keycodes_is_key - Is what the display gave a key, and not a pointer event or a marker?
 * @c: what wpe_paint_modal_getch returned.
 *
 * A click (-1), a wheel step, the marks of a paste and a code that only says the loop
 * must go round are not keys: the view shows keys, so they leave the last key's lines
 * as they were and the bytes of the key after them are its own.
 * Return: 1 for a key.
 */
static int keycodes_is_key(int c)
{
 if (c <= 0)
  return(0);
 return(!wpe_key_is_notice(c));
}

/**
 * keycodes_button_name - The words for the mouse button of the click just read.
 * Return: the words, or NULL when no button is down (it was let go).
 */
static const char *keycodes_button_name(void)
{
 extern struct mouse e_mouse;

 if (e_mouse.b & E_MOUSE_BTN_LEFT)
  return("the left button");
 if (e_mouse.b & E_MOUSE_BTN_MIDDLE)
  return("the middle button");
 if (e_mouse.b & E_MOUSE_BTN_RIGHT)
  return("the right button");
 return(NULL);
}

/**
 * keycodes_note_event - Write what arrived into the view's lines.
 * @k: the view; @c: what wpe_paint_modal_getch returned.
 *
 * What the user gets: a key takes the lines; a click is named as a click on
 * a line of its own under them, so the last key's lines stay to be read.
 * Return: 1 when a line changed.
 */
static int keycodes_note_event(KeyCodes *k, int c)
{
 const char *button;

 if (keycodes_is_key(c))
 {
  keycodes_note(k, c);
  k->line[KEYCODES_CLICK_LINE][0] = '\0';
  return(1);
 }
 button = keycodes_button_name();
 if (c >= 0 || button == NULL)
  return(0);
 WPE_FMT_SHOWN(k->line[KEYCODES_CLICK_LINE], "Click:    %s, no key", button);
 wpe_ui_trace("key codes: click of %s", button);
 return(1);
}

/**
 * keycodes_loop - Show each key and click that arrives until q or Esc.
 * @k: the view, its box open.
 */
static void keycodes_loop(KeyCodes *k)
{
 for (;;)
 {
  int c;

  e_key_fold_hold(1);
  c = wpe_paint_modal_getch();
  e_key_fold_hold(0);
  if (keycodes_is_key(c) && keycodes_closes(k, c))
   break;
  if (!keycodes_note_event(k, c))
   continue;
  if (k->box.pic != NULL)
   e_close_view((PIC *)k->box.pic, 1);
  k->box.pic = NULL;
  if (wpe_box_replace(&k->box) != WPE_BOX_DRAWN)
   break;
 }
}

/**
 * e_key_codes - Show what each key sends and what the editor makes of it.
 * @f: the window it was asked from.
 *
 * What the user gets: when a key does nothing, press it here.  The box shows
 * the bytes the terminal sent (or the keysym a graphical display got), the
 * code the editor decoded, what the key does in the style in use, and which
 * keyboard protocol the terminal answered, so "my key does nothing" becomes
 * a report with bytes in it.  q or Esc closes it.
 */
int e_key_codes(FENSTER *f)
{
 KeyCodes *k = calloc(1, sizeof *k);

 if (k == NULL)
  return(0);
 k->f = f;
 WPE_FMT_SHOWN(k->line[0], "Press a key to see what it sends.");
 k->box.what = "the key-codes view";
 k->box.self = k;
 k->box.refresh = keycodes_refresh;
 k->box.draw = keycodes_draw;
 if (wpe_box_open(&k->box) == WPE_BOX_DRAWN)
 {
  fk_cursor(0);
  keycodes_loop(k);
  if (k->box.pic != NULL)
   e_close_view((PIC *)k->box.pic, 1);
  k->box.pic = NULL;
  wpe_box_close(&k->box);
  fk_cursor(1);
  e_cursor(f, 0);
 }
 free(k);
 return(0);
}
