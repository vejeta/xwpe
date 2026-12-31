/* we_hfkt.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "edit.h"
#include "we_fdloop.h"
#include "we_fit.h"
#include "we_fmt.h"
#include "we_rowkey.h"

/**
 * e_num_kst - A box with one number field and Ok and Cancel.
 * @s: the box's name and the field's label; @num: the number shown first;
 * @type: the range and places of the number; @f: the window it opens over;
 * @n, @sw: the field's own @nc and Alt key, as e_add_numstr takes them.
 *
 * What the user gets: the number he typed when he chose Ok, and -1 when he
 * cancelled, so a caller that acts only on a number from 0 up changes nothing
 * on Cancel.
 */
int e_num_kst(char *s, int num, const WpeNumberType *type, FENSTER *f, int n, int sw)
{
 int ret, nz = WpeNumberOfPlaces(type->max);
 int field_w = nz < 10 ? 10 : nz;
 int label_len = strlen(s) + 1;
 int inner_w = label_len + 2 + field_w + 4;
 int dlg_w = inner_w + 2;
 int xa = f->a.x + (f->e.x - f->a.x - dlg_w) / 2;
 int ya = f->a.y + (f->e.y - f->a.y - 8) / 2;
 char *tmp = wpe_fmt_dup("%s:", s);
 W_OPTSTR *o = e_init_opt_kst(f);

 if (!o || !tmp)
  return(-1);
 if (xa < 0) xa = 0;
 if (ya < 1) ya = 1;
 o->xa = xa;  o->ya = ya;
 o->xe = xa + dlg_w;  o->ye = ya + 8;
 o->bgsw = 0;
 o->name = s;
 o->crsw = AltO;
 e_add_numstr(3, 2, label_len + 3, 2, type, n, sw, tmp, num, o);
 FREE(tmp);
 { int btn_w = inner_w - 4;
   e_add_bttstr(btn_w / 3 - 1, 5, 1, AltO, " Ok ", NULL, o);
   e_add_bttstr(2 * btn_w / 3 - 1, 5, -1, WPE_ESC, "Cancel", NULL, o);
 }
 ret = e_opt_kst(o);
 num = (ret == AltO) ? o->nstr[0]->num : -1;   /* only Ok is a number; Cancel, Esc and a box that did not open are not */
 freeostr(o);
 return(num);
}

/*   e_str_len (the length of a line) lives with the lines, in we_buffer.c */

#if 0
/*   determine number of chars in a string */
int e_str_nrc(unsigned char *s)
{
 int i;

 for (i = 0; *(s+i) != '\0'; i++)
  ;
 return (i);
}

/*   capitalize letters (German) */
int e_toupper(int c)
{
 if (c >= 'a' && c <= 'z')
  c = c - 'a' + 'A';
 else if (c >= 0xe0 && c <= 0xfe)
  c = c - 0x20;
 return (c);
}
#endif

/*           COLOR - fill struct with constants           */
COLOR e_s_x_clr(int f, int b)
{
 COLOR c;

 c.f = f;
 c.b = b;
 c.fb = 16*b + f;
 return(c);
}

COLOR e_n_x_clr(int fb)
{
 COLOR f;

 f.fb = fb;
 f.b = fb / 16;
 f.f = fb % 16;
 return(f);
}

COLOR e_s_t_clr(int f, int b)
{
 COLOR c;

 c.f = f;
 c.b = b;
 c.fb = f;
 return(c);
}

COLOR e_n_t_clr(int fb)
{
 COLOR f;

 f.fb = fb;
 f.b = fb;
 f.f = fb;
 return(f);
}

/*            POINT - fill struct with constants            */
POINT e_set_pnt(int x, int y)
{
 POINT p;

 p.x = x;
 p.y = y;
 return(p);
}

/* Columns the bottom row keeps free: the one it is drawn from, and the
   last one. */
#define E_STATUS_MARGIN 2

/* A status line that stays on the bottom row until the next key, or NULL. */
static char *e_status_held_line;
static char *e_status_stood_line;   /* a line that stays through the user's keys, until ended */
static int (*e_status_stood_still)(void);   /* is it still true?  NULL: until ended */
static const char *(*e_status_stood_words)(void);   /* the words now, or NULL for none now; NULL here: fixed words */
static int e_status_stood_hidden;           /* the words function said none: the line is off the row for now */
static int64_t e_status_stood_since;        /* on the row without a break since then; 0 while it is not */
#define E_STATUS_NEWS_MS 5000             /* how long news stays in sight before a key takes it away */
static int e_status_stand_look(void);
static int e_status_words_look(void);
static void e_status_stand_drop(void);

/**
 * e_status_room - How many characters of a status line the bottom row shows.
 *
 * A caller that composes a line from parts asks first, so the part the user
 * must read is the one that fits.
 * Return: the columns, less the margin.
 */
int e_status_room(void)
{
 return MAXSCOL - E_STATUS_MARGIN;
}

/* The column the status line starts in, and the text drawer's "no hot key". */
#define E_STATUS_FIRST_COL 1
#define E_STATUS_NO_HOT    (-1)

/**
 * e_status_frame - Outline the status line on the graphical screens.
 * @cells: the cells the line takes.
 *
 * The line has been drawn with that outline since the graphical screens
 * were added; the terminal draws none.
 */
static void e_status_frame(int cells)
{
#ifdef NEWSTYLE
 if (WpeIsXwin())
  e_make_xrect(E_STATUS_FIRST_COL - 1, MAXSLNS - 1,
               E_STATUS_FIRST_COL + cells, MAXSLNS - 1, 0);
#else
 (void)cells;
#endif
}

/**
 * e_status_stand_in_sight - Count how long the user has had the standing line before him.
 * @text: the line the row is drawn with now.
 *
 * What the user gets: news he could not read is not taken for read.  In a
 * read-only window each letter puts "the text is unchanged" over it, so its
 * time starts again when it is back on the row.
 */
static void e_status_stand_in_sight(const char *text)
{
 if (e_status_stood_line == NULL || strcmp(text, e_status_stood_line) != 0)
  e_status_stood_since = 0;
 else if (e_status_stood_since == 0)
  e_status_stood_since = wpe_clock_ms();
}

/**
 * e_status_paint - Write one line of text over the bottom row.
 * @fb: the colours; @text: the line.
 *
 * The bottom row is where the user reads why a key did nothing or what the
 * editor just decided for him; a line too long for the screen keeps its end,
 * counted in the cells it is drawn in, so a line of accented or wide letters
 * is cut where it reaches the edge and never inside a letter.
 * The caller refreshes the screen.
 */
void e_status_paint(FARBE *fb, const char *text)
{
 int room = e_status_room();
 size_t size = WPE_FIT_SIZE(room);
 char *shown;
 WpeFit fit;

 if (!fb || room <= (int)strlen(WPE_FMT_CUT_MARK))
  return;
 if (e_status_stood_words && e_status_stood_line && strcmp(text, e_status_stood_line) == 0 &&
     e_status_words_look() && e_status_stood_line && !e_status_stood_hidden)
  text = e_status_stood_line;     /* the row is drawn at the width it has now: the words that fit it */
 if ((shown = MALLOC(size)) == NULL)
  return;
 e_status_stand_in_sight(text);
 /* A line too long for the screen keeps its end, where the part of a long
    file name the user knows is, and starts with "...". */
 fit = wpe_fit_end(shown, size, text, room);
 e_blk(MAXSCOL, 0, MAXSLNS - 1, fb->mt.fb);
 e_pr_text(E_STATUS_FIRST_COL, MAXSLNS - 1, shown, fb->ms.fb, 0,
           E_STATUS_NO_HOT, fb->ms.fb);
 e_status_frame(fit.cells);
 e_row_keys_drawn(text, shown, E_STATUS_FIRST_COL);
 FREE(shown);
}

/**
 * e_status_hold - Keep a status line on the bottom row until the next key.
 * @text: the line.
 *
 * For a line the editor says while it goes on working by itself (a debugger
 * chosen for the file's language, then started): the windows that work
 * repaints next would put the key hints back at once and the user would
 * never read it.  Every repaint of the bar paints this line instead until
 * the user presses a key.
 */
void e_status_hold(const char *text)
{
 e_status_drop_held();
 e_status_held_line = WpeStrdup(text);
}

/* A line laid over the kept one for a while (e_status_over), or NULL. */
static const char *e_status_over_line;

/* The line the bottom row shows until it goes: the one laid over, else the
   kept one, else NULL. */
static const char *e_status_row_line(void)
{
 if (e_status_over_line)
  return(e_status_over_line);
 return(e_status_held_line);
}

/* What the screen's owner calls a status line kept for later, in its trace. */
#define E_STATUS_KEPT_WHAT "a status line"

/**
 * e_status_show_held - Draw the line kept for the bottom row.
 * @data: unused.
 *
 * Run by the screen's owner once no box, menu or User Screen holds the
 * screen.  A key pressed since, or a newer line, has already taken the
 * line's place, and then nothing is drawn: the user never reads a line
 * that is no longer the last one said.
 */
static void e_status_show_held(void *data)
{
 (void)data;
 if (!e_status_held_line || !WpeEditor || !WpeEditor->fb)
  return;
 e_status_paint(WpeEditor->fb, e_status_row_line());
 e_refresh();
}

/**
 * e_status_keep_until_free - Keep a line for the bottom row while the
 * screen is not the editor's.
 * @text: the line.
 *
 * For a line the editor says by itself, from the loop (a stream that
 * stopped reading, a stream it cannot watch, why it gave up waiting for an
 * answer): while a box, a menu, the User Screen or a command the editor
 * waits for has the screen, the line is not drawn over it.  It is kept
 * until the next key, and drawn as soon as the screen is the editor's
 * again.
 * Return: 1 when the line was kept for later (nothing to draw now), 0 when
 * the caller draws it now.
 */
int e_status_keep_until_free(const char *text)
{
 if (wpe_paint_idle())
  return(0);
 e_status_hold(text);
 wpe_paint_request(e_status_show_held, NULL, E_STATUS_KEPT_WHAT);
 return(1);
}

/**
 * e_status_say_when_free - Say a line on the bottom row, now or when the
 * screen is free, as the screen's owner decides.
 * @text: the line.
 *
 * For a line the editor says by itself, from the loop or from a child's end
 * (a program that did not start, a stream that stopped reading): it is on
 * the bottom row at once when no box is drawn and no command has the
 * terminal, and when the screen is free again otherwise.  Either way it
 * stays until the next key.
 */
void e_status_say_when_free(const char *text)
{
 e_status_hold(text);
 wpe_paint_show(e_status_show_held, NULL, E_STATUS_KEPT_WHAT);
}

/**
 * e_status_holds - Is a status line kept on the bottom row until the next key?
 *
 * A painter that repaints its own line every second (the waiting line) asks
 * first, so a sentence the user has to read, such as "the ninth key was not
 * kept", is not wiped by the next tick before it can be read.
 * Return: 1 when a line waits for the next key.
 */
int e_status_holds(void)
{
 return(e_status_held_line != NULL);
}

/**
 * e_status_held_is - Is the line kept until the next key exactly @text?
 * @text: a line a caller said itself.
 *
 * A painter that repeats its own line asks first, so it never draws over
 * what another part of the editor said meanwhile.
 * Return: 1 when it is.
 */
int e_status_held_is(const char *text)
{
 return(e_status_held_line != NULL && text != NULL && strcmp(e_status_held_line, text) == 0);
}

/**
 * e_status_held_begins - The line kept until the next key, when it starts
 * with @head.
 *
 * For a line that must not wipe what the user still has to read: it is said
 * behind it.
 * Return: the kept line, or NULL.
 */
const char *e_status_held_begins(const char *head)
{
 if (e_status_held_line == NULL || strncmp(e_status_held_line, head, strlen(head)) != 0)
  return(NULL);
 return(e_status_held_line);
}

/**
 * e_status_over - Lay a line over the bottom row, or take it off.
 * @text: a constant line, or NULL to take it off.
 *
 * The line kept below stays its owner's: it can be dropped or replaced
 * meanwhile, and what is still kept shows when this one goes.
 */
void e_status_over(const char *text)
{
 e_status_over_line = text;
}

/**
 * e_status_keep_under - Keep an answer while another line lies over the row.
 * @text: the answer.
 *
 * What the user gets: a paste too long for its input says so when the paste
 * is over.  Drawn over the paste's count, the answer went with it.
 * Return: 1 when the answer is kept and shows once the row is free, until the
 * next key; 0 when nothing lies over the row and the caller draws it.
 */
int e_status_keep_under(const char *text)
{
 if (!e_status_over_line)
  return(0);
 e_status_hold(text);
 return(1);
}

/**
 * e_status_drop_held - Forget the status line kept until the next key.
 *
 * A newer status line takes the row, so an older one must not come back
 * with the next repaint.
 * Return: 1 when a line was being kept.
 */
int e_status_drop_held(void)
{
 if (!e_status_held_line)
  return(0);
 WpeFree(e_status_held_line);
 e_status_held_line = NULL;
 return(1);
}

/**
 * e_status_drop_held_line - Forget the kept status line if it is @text.
 * @text: the line that is no longer true.
 *
 * For a line that stops being true without a key (the debugger's "the
 * program is running" once the program stops): the next repaint of the
 * bar shows the key hints again, while a newer line said meanwhile stays.
 * Return: 1 when the line was being kept.
 */
int e_status_drop_held_line(const char *text)
{
 if (!e_status_held_line || !text || strcmp(e_status_held_line, text))
  return(0);
 return(e_status_drop_held());
}

/* What the screen's owner calls the bottom row given back, in its trace. */
#define E_STATUS_BACK_WHAT "the bottom row after a line that is over"

/** e_status_show_bar - Draw the bottom row as it is now: the key hints, or a newer line. */
static void e_status_show_bar(void *data)
{
 (void)data;
 if (!WpeEditor || !WpeEditor->fb)
  return;
 e_pr_uul(WpeEditor->fb);
 e_refresh();
}

/**
 * e_status_take_back - The line said on the bottom row is over: take it back now.
 * @text: the line, as it was said.
 *
 * For a line that is true only while the editor waits ("Waiting for java
 * -version (at most 5 s)"): when the wait ends the user reads the key hints
 * again at once, and not a wait that is long over until he presses a key.  A
 * newer line said meanwhile stays.  Drawn now, or when the screen is free.
 */
void e_status_take_back(const char *text)
{
 if (e_status_drop_held_line(text))
  wpe_paint_show(e_status_show_bar, NULL, E_STATUS_BACK_WHAT);
}

/**
 * e_status_news_was_read - A key came: end news that has been in sight long enough.
 *
 * Return: 1 when the line ended here.
 */
static int e_status_news_was_read(void)
{
 if (e_status_stood_line == NULL || e_status_stood_still == NULL || e_status_stood_since == 0 ||
     wpe_clock_ms() - e_status_stood_since < E_STATUS_NEWS_MS || (*e_status_stood_still)() != E_STATUS_NEWS)
  return(0);
 e_status_stand_drop();
 return(1);
}

/**
 * e_status_key_pressed -The user pressed a key: put the key hints back.
 * @f: the window on top.
 *
 * The kept status line has been read once the user acts, so the bottom row
 * names the keys again, as it does after any other status line.  A byte of
 * a terminal paste is not that act: what a paste was answered with ("Input
 * at its limit") is still there when the paste is over, and goes with the
 * first key the user types.
 */
void e_status_key_pressed(FENSTER *f)
{
 extern int g_bracketed_paste;      /* the key in hand is a byte of a paste */
 int ended, dropped;

 if (g_bracketed_paste)
  return;
 ended = e_status_stand_look() || e_status_news_was_read();
 dropped = e_status_drop_held() || ended;
 if (e_status_stood_line && !e_status_stood_hidden)
 {
  e_status_hold(e_status_stood_line);   /* a standing line outlives the keys */
  if (f && f->fb)
  {
   e_status_paint(f->fb, e_status_stood_line);
   e_refresh();
  }
  return;
 }
 if (!dropped || !f || !f->fb)
  return;
 e_pr_uul(f->fb);
 e_refresh();
}

/**
 * e_status_stand - Keep a line on the bottom row through the user's keys.
 * @text: the line.
 *
 * For a state that lasts until something ends it (a question of the assistant
 * that waits for the user, who goes on typing): every key that would put the
 * key hints back puts this line back instead, until e_status_stand_end.
 */
void e_status_stand(const char *text)
{
 e_status_stand_while(text, NULL);
}

/**
 * e_status_stand_while - Keep a line on the bottom row for as long as it is true.
 * @text: the line; @still: answers E_STATUS_OVER once it is not (NULL: until it is ended).
 *
 * What the user gets: a line that says where to go ("Alt-A A to go to it") is
 * off the row as soon as he is there, by a key, a click or the close of the
 * window above, and none of those ways has to know about the line.  The row
 * asks before it draws the line again.  While the answer is E_STATUS_NEWS, his
 * next key gives the row back to the key hints once the line has been in sight
 * for E_STATUS_NEWS_MS; a burst of typing before that does not take it away.
 */
void e_status_stand_while(const char *text, int (*still)(void))
{
 char *copy = WpeStrdup(text);

 if (copy == NULL)
  return;
 e_status_stood_still = still;
 e_status_stood_since = 0;             /* counted from when it is first drawn */
 WpeFree(e_status_stood_line);
 e_status_stood_line = copy;
 e_status_hold(e_status_stood_line);
 wpe_paint_show(e_status_show_held, NULL, E_STATUS_KEPT_WHAT);   /* now, or when the screen is free */
}

/**
 * e_status_stand_drop - Forget the standing line; the caller draws the row.
 */
static void e_status_stand_drop(void)
{
 e_status_drop_held_line(e_status_stood_line);
 WpeFree(e_status_stood_line);
 e_status_stood_line = NULL;
 e_status_stood_still = NULL;
 e_status_stood_words = NULL;
 e_status_stood_hidden = 0;
}

/**
 * e_status_stand_words - Keep a line on the bottom row whose words follow where the user stands.
 * @words: gives the words now (valid until its next call), or NULL for none now.
 *
 * What the user gets: a state that waits for him names the key that works
 * where he stands.  The row asks @words again at every key, every repaint of
 * the bar and every box that opens, and puts the new words on the row; with
 * none (a box that names its own keys is up) the line leaves the row until
 * there are words again.  It stays until e_status_stand_words_end.
 */
void e_status_stand_words(const char *(*words)(void))
{
 const char *now = (*words)();

 e_status_stand_while(now ? now : "", NULL);
 e_status_stood_words = words;
 e_status_stood_hidden = (now == NULL);
 if (e_status_stood_hidden)
  e_status_drop_held_line(e_status_stood_line);
 else
  wpe_ui_trace("status row words: %s", e_status_stood_line);
}

/**
 * e_status_stand_end - The state the standing line told of is over: take the line off the row.
 *
 * What the user gets: a line that asks for a key ("Alt-A O to answer") is
 * gone once he has pressed it, and does not ask again until something else
 * happens to draw the row.  Drawn now, or when the screen is free.
 */
void e_status_stand_end(void)
{
 if (e_status_stood_line == NULL)
  return;
 e_status_stand_drop();
 wpe_paint_show(e_status_show_bar, NULL, E_STATUS_BACK_WHAT);
}

/**
 * e_status_stand_words_end - The state a line of e_status_stand_words told of is over.
 * @words: the function the line was stood with; another standing line stays.
 */
void e_status_stand_words_end(const char *(*words)(void))
{
 if (e_status_stood_words == words)
  e_status_stand_end();
}

/**
 * e_status_words_look - Ask the standing line for its words, and put them on the row.
 *
 * Return: 1 when the row is to be drawn again, 0 when nothing changed.
 */
static int e_status_words_look(void)
{
 const char *now;
 char *copy;

 if (e_status_stood_line == NULL || e_status_stood_words == NULL)
  return(0);
 now = (*e_status_stood_words)();
 if (now == NULL)
 {
  if (e_status_stood_hidden)
   return(0);
  e_status_stood_hidden = 1;
  e_status_drop_held_line(e_status_stood_line);
  return(1);
 }
 if (!e_status_stood_hidden && strcmp(now, e_status_stood_line) == 0)
  return(0);
 copy = WpeStrdup(now);
 if (copy == NULL)
  return(0);
 WpeFree(e_status_stood_line);
 e_status_stood_line = copy;
 e_status_stood_hidden = 0;
 e_status_stood_since = 0;
 e_status_hold(e_status_stood_line);
 wpe_ui_trace("status row words: %s", e_status_stood_line);
 return(1);
}

/**
 * e_status_stand_gives_way - The bar has new keys to name: a line that only says where to go leaves the row.
 *
 * What the user gets: when his program stops in the debugger, the stepping
 * keys are on the bottom row at once, and not behind the news of a task that
 * ended before.  A line of a state that waits for him (a question) stays.
 */
void e_status_stand_gives_way(void)
{
 if (e_status_stood_line != NULL && e_status_stood_still != NULL)
  e_status_stand_drop();
}

/**
 * e_status_words_take - The standing line takes the words that fit where the user stands now, and draws nothing.
 *
 * For the repaint of the whole desk, which draws the row after it: the row is not drawn twice.
 */
void e_status_words_take(void)
{
 (void)e_status_words_look();
}

/**
 * e_status_words_changed - Where the user stands changed: the standing line takes the words that fit it.
 *
 * Called by the screen's owner when a box opens or closes and before a key is read.  The row is drawn
 * again at once when the words changed, over a box that names no keys too.
 */
void e_status_words_changed(void)
{
 if (!e_status_words_look() || e_status_stood_line == NULL || e_status_stood_hidden)
  return;
 if (WpeEditor && WpeEditor->fb)
 {
  e_status_paint(WpeEditor->fb, e_status_stood_line);
  e_refresh();
 }
}

/**
 * e_status_stand_look -End the standing line when it is not true any more.
 *
 * Return: 1 when it ended here, and the row is to be drawn again.
 */
static int e_status_stand_look(void)
{
 if (e_status_words_look())
  return(1);
 if (e_status_stood_line == NULL || e_status_stood_still == NULL || (*e_status_stood_still)())
  return(0);
 e_status_stand_drop();
 return(1);
}

/* Room for "could not watch <what>: too many open streams". */
#define E_FD_REFUSAL_LINE_MAX 160

/**
 * e_status_say_anywhere - Keep a line on the bottom row until the next key,
 * from any part of the editor.
 * @text: the line.
 *
 * For a line said from code that has no window at hand (a stream's
 * callback): it is painted at once when the screen is the editor's, when a
 * box closes otherwise, and every repaint of the bar keeps it until the
 * user presses a key.
 */
static void e_status_say_anywhere(const char *text)
{
 e_status_say_when_free(text);
}

/**
 * e_fd_watch - Let the editor's loop wake for @fd, or say why it cannot.
 * @fd, @events, @cb, @data: as wpe_fd_add; @what: what the user would miss,
 * in his words ("the AI reply", "the build output").
 *
 * The loop watches a fixed number of streams.  When they are all taken, an
 * AI reply, a build's output, a debugger's answer or a language server's
 * updates would otherwise never arrive and the user would wait for them;
 * instead he reads "could not watch <what>: too many open streams" on the
 * bottom row, and the caller ends what it started (closes the stream, ends
 * the session) so nothing is left waiting.
 *
 * The contract for @cb: each time it runs, it either consumes what made
 * @fd ready (reads the data, reads the end of file and closes or unwatches
 * the stream) or stops watching @fd (wpe_fd_del, or a new registration
 * without POLLIN until it can consume again).  An early return that does
 * neither, because a window is closed, a dialog is open or a session is
 * ending, leaves @fd ready: the loop's next poll() returns at once and the
 * editor uses a whole core until something else drains it, since no key
 * read of any display waits between polls to pace it.  Keep
 * the data instead (on the User Screen, in a buffer for later), or
 * unwatch.  A wake-only watch (@cb NULL) belongs to a loop that reads @fd
 * itself after every poll.
 * Return: 0 when the fd is watched, -1 when the caller must give it up.
 */
int e_fd_watch(int fd, int events, wpe_fd_callback cb, void *data, const char *what)
{
 char line[E_FD_REFUSAL_LINE_MAX];

 if (wpe_fd_add(fd, events, cb, data) == 0)
  return(0);
 wpe_fd_refusal(what, fd, line, sizeof line);
 e_status_say_anywhere(line);
 return(-1);
}

/**
 * e_fd_key_wait - Sleep in the editor's loop until a key, a stream or a
 * timer wakes it.
 * @keyboard_watched: whether the loop watches the keyboard's descriptor.
 *
 * With the keyboard watched the editor sleeps until something happens; when
 * it could not be watched, the sleep is cut short so a key is still read
 * within a moment and the editor never stops answering the user.  That sleep
 * is a real one even when nothing at all is registered with the loop (the
 * keyboard's reader waits nowhere else), so the editor never turns without
 * sleeping and uses a whole core.
 *
 * A display calls this when no key is waiting for the editor's reader, or,
 * during an X11 scrollbar drag, while keys wait in the queue on purpose for
 * after the drag; so the breakpoints the user changed in the keys just
 * handled are told to a running debugger here, as one net change, before the
 * editor sleeps.
 */
void e_fd_key_wait(int keyboard_watched)
{
#ifdef DEBUGGER
 e_d_run_flush_live_sync();
#endif
 if (keyboard_watched)
  wpe_fd_poll(-1);
 else
  wpe_fd_poll_held(WPE_FD_POLL_MS);
}

/**
 * e_fd_hold_wait - Sleep in the editor's loop while a mouse button is held,
 * until the pointer, a stream or a timer wakes it, or @bound_ms passes.
 * @watched: whether the loop watches the descriptor the pointer's events
 * arrive on (the display's connection, the terminal's input).
 * @bound_ms: the longest wait, or -1 for none but the timers'.
 *
 * What the user gets: a button held down never stops the editor serving the
 * rest of its loop, so a terminate request, a child that ended or a reply
 * that came is served within one wait, and the editor never turns without
 * sleeping.  With the descriptor unwatched the wait is cut short, as for a
 * key, so the pointer is still looked at within a moment.  The breakpoints
 * the user changed are told to a running debugger here, as one net change,
 * as before a key wait.
 */
void e_fd_hold_wait(int watched, int bound_ms)
{
#ifdef DEBUGGER
 e_d_run_flush_live_sync();
#endif
 if (!watched && (bound_ms < 0 || bound_ms > WPE_FD_POLL_MS))
  bound_ms = WPE_FD_POLL_MS;
 wpe_fd_poll_held(bound_ms);
}

/**
 * e_status_bar_row_sync - Make the next refresh copy the whole bottom row.
 *
 * The incremental Xft refresh copies only the bounding box of cells whose
 * char/attr differ from altschirm[].  When the bar is repainted after a
 * window that overlapped this row closes (e.g. the File-Manager), cells
 * whose glyph happens to be unchanged are skipped, so stale pixels survive
 * in the backbuf.  Breaking the altschirm sync for the whole row makes the
 * next e_refresh re-render and copy row MAXSLNS-1 in full.
 */
static void e_status_bar_row_sync(void)
{
 int j;

 for (j = 0; j < MAXSCOL; ++j)
  altschirm[(MAXSLNS - 1) * MAXSCOL + j].ch = -1;
}

/* Room for what the window on top says for its cursor's row: a path and
   its line. */
#define E_STATUS_CURSOR_MAX (WPE_PATH_SIZE + 16)

/* What the bottom row last showed for the window on top's cursor row, "" for
   the key hints.  The owner compares against it, so the row is repainted and
   traced only when the answer changed. */
static char e_status_cursor_shown[E_STATUS_CURSOR_MAX];

/**
 * e_status_cursor_text - What the window on top says for its cursor's row.
 * @out, @n: the text.
 *
 * Only while the screen is the editor's: a menu, a box or the File Manager
 * keeps the bar it painted.
 * Return: 1 with the text, 0 when the window says nothing there.
 */
static int e_status_cursor_text(char *out, size_t n)
{
 if (!WpeEditor || WpeEditor->mxedt <= 0 || !wpe_paint_idle())
  return(0);
 return(e_pane_cursor_says(WpeEditor->f[WpeEditor->mxedt], out, n));
}

/**
 * e_status_shows_hints - Does the bottom row show the key hints now?
 *
 * What the user gets: a click on the bottom row runs an entry of the bar
 * only when the bar is what the row shows; on a path or a line the editor
 * said, the click does nothing, so reading the file name at the end of a path
 * never closes the window or ends the debugger.
 * Return: 1 for the hints, 0 for a held line or a cursor row's path.
 */
int e_status_shows_hints(void)
{
 char text[E_STATUS_CURSOR_MAX];

 if (e_status_row_line())
  return(0);
 return(!e_status_cursor_text(text, sizeof text));
}

/**
 * e_status_cursor_record - Remember what the cursor row's text now is, and
 * trace it when it changed.
 * @text: the path shown, or "" for the hints.
 *
 * A test reads the trace line: "cursor-row <text>", "cursor-row -" for the
 * hints.
 */
static void e_status_cursor_record(const char *text)
{
 if (!strcmp(e_status_cursor_shown, text))
  return;
 WPE_FMT_SHOWN(e_status_cursor_shown, "%s", text);
 wpe_ui_trace("cursor-row %s", text[0] ? text : "-");
}

/**
 * e_status_cursor_moved - The cursor may be on another row of the window on
 * top: repaint the bottom row if what that row says changed.
 * @top: the window on top.
 *
 * Called once after every key and click handled in a window.  It paints only
 * through e_pr_uul, so a held line and the idle test win as they do for every
 * other repaint.
 */
void e_status_cursor_moved(FENSTER *top)
{
 char now[E_STATUS_CURSOR_MAX];

 if (e_status_stand_look() && top && top->fb)
 {
  e_pr_uul(top->fb);
  e_refresh();
 }
 if (e_status_row_line() || !top || !top->fb)
  return;
 if (!e_status_cursor_text(now, sizeof now))
  now[0] = '\0';
 if (!strcmp(now, e_status_cursor_shown))
  return;
 e_pr_uul(top->fb);
 e_refresh();
}

/* A line was on the row when the outermost box opened: it stays drawn while a box is up. */
static int e_bottom_row_line_kept;

/**
 * e_bottom_row_box_opens - A box is about to take the screen: note whether a status or flash line is on the row.
 *
 * Call before the line kept until the next key is dropped (a box drops it so it cannot come back over the
 * box), because the line itself stays drawn and the row must not be wiped under it.
 */
void e_bottom_row_box_opens(void)
{
 e_status_stand_look();
 if (e_status_row_line())
  e_bottom_row_line_kept = 1;
}

/** e_bottom_row_box_gone - The last box is gone: the row is the bar's to draw again. */
void e_bottom_row_box_gone(void)
{
 e_bottom_row_line_kept = 0;
}

/**
 * e_bottom_row_text - Leave the bottom row empty or with the words of the box that is open, in the bar's colour.
 * @fb: the colours; @text: the keys the box takes, NULL for none.
 *
 * What the user gets: under a box the row names no key of the window behind it (none of them works while the box
 * is up); it is empty, or names the box's own keys.  A flash or a status line on the row stays.
 */
void e_bottom_row_text(FARBE *fb, const char *text)
{
 e_status_stand_look();
 if (e_status_stood_hidden)
  e_bottom_row_line_kept = 0;      /* the standing line stepped aside for this box: its words are not on the row any more */
 if (e_bottom_row_line_kept || e_status_row_line())
  return;
 e_row_keys_gone();
 e_blk(MAXSCOL, 0, MAXSLNS-1, fb->mt.fb);
 if (text)
  e_pr_str(1, MAXSLNS - 1, text, fb->mt.fb, -1, -1, fb->mt.fb, fb->mt.fb);
}

/**
 * e_status_bar_limit - The last column the bottom bar may use.
 *
 * The right edge of the row belongs to the project label when there is one, so the last entry of the bar never
 * draws into it; the drawing and a click on the bar both ask for it.
 */
int e_status_bar_limit(void)
{
 extern const char *e_prj_status_label(void);
 const char *prj = e_prj_status_label();

 return(prj ? MAXSCOL - 3 - (int)strlen(prj) : MAXSCOL - 1);
}

int e_pr_uul(FARBE *fb)
{
 extern WOPT *blst;
 extern int nblst;
 extern const char *e_prj_status_label(void);
 char cursor_text[E_STATUS_CURSOR_MAX];
 int i, rlim;
 const char *prj;
 WpeBarView view;

 e_status_stand_look();
 if (e_status_row_line())
 {
  e_status_paint(fb, e_status_row_line());
  e_status_bar_row_sync();
  return(0);
 }
 if (wpe_paint_box_row_keys())
 {
  e_bottom_row_text(fb, wpe_paint_box_row_keys());     /* under a box the row names the box's keys, whoever repaints it */
  return(0);
 }
 if (e_status_cursor_text(cursor_text, sizeof cursor_text))
 {
  e_status_paint(fb, cursor_text);
  e_status_bar_row_sync();
  e_status_cursor_record(cursor_text);
  return(0);
 }
 e_status_cursor_record("");
 /* Reserve the right edge for the project label so the last button never
    draws into it, regardless of bar contents or label length. */
 prj = e_prj_status_label();
 rlim = e_status_bar_limit();
 e_row_keys_gone();
 e_blk(MAXSCOL, 0, MAXSLNS-1, fb->mt.fb);
 e_bar_view(blst, nblst, rlim, &view);
 for (i = 0; i < view.n; ++i)
 {
  const WOPT *entry = &blst[view.idx[i]];

  e_pr_str_scan(view.x[i]+1, MAXSLNS-1, entry->t, fb->mt.fb,
                entry->s, entry->n, fb->ms.fb, view.x[i],
                i == view.n-1 ? rlim : view.x[i+1]-1);
 }
 if (prj)
  e_pr_str(MAXSCOL - 2 - strlen(prj), MAXSLNS - 1,
           prj, fb->ms.fb, -1, -1, fb->ms.fb, fb->mt.fb);
 e_status_bar_row_sync();
 return(i);
}

