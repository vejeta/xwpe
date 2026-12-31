/* we_e_aus.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "edit.h"
#include "we_fieldview.h"
#include "we_rowread.h"
#include "progr.h"

/**
 * e_utf8_prev - Where the character before @pos of a field of @len bytes
 * starts: Left and Backspace in a dialog field take the character the field
 * draws, a letter with the marks typed after it, by the same rule as Right
 * and Delete.
 */
static int e_utf8_prev(unsigned char *s, int pos, int len)
{
 if (pos <= 0) return 0;
 return e_utf8_place_before(s, pos, len);
}

/** e_utf8_next - Where the character at @pos of a field ends: Right, Delete. */
static int e_utf8_next(unsigned char *s, int pos, int len)
{
 if (pos >= len) return len;
 return e_utf8_place_end(s, pos, len);
}

/**
 * e_utf8_visual_width - The cells a field draws the bytes [@from, @to) in.
 *
 * What the user gets: the caret stands where the field drew the text, a
 * control byte as the two cells of its ^X, a letter with the marks typed
 * after it as the one cell they share and a wide letter as its two, so the
 * caret never lands inside a character or past the text.
 */
static int e_utf8_visual_width(unsigned char *s, int from, int to)
{
 int w = 0, pos = from;

 while (pos < to && s[pos])
 {
  WpeShownUnit u = wpe_shown_cluster(s + pos, to - pos);

  w += u.cells;
  pos += u.bytes;
 }
 return w;
}

static int e_dialog_encode_char(int c, unsigned char *out)
{
 extern int e_codepoint_to_utf8(int cp, unsigned char *out);

 if (c < 0x80)
 {
  out[0] = c;
  return 1;
 }
 return e_codepoint_to_utf8(c, out);
}

/**
 * e_field_key_is_text - Is this key a typed character for a text field?
 * @c: the key the backend returned.
 *
 * What the user gets: a letter he types, an accented one, a euro sign or a
 * musical clef, goes into the field as that character; an editor key such as
 * F1 or Alt-N never does, because it lies above Unicode.
 * Return: non-zero when @c is a character to insert.
 */
static int e_field_key_is_text(int c)
{
 return wpe_code_is_text(c);
}


/*
   draw entire screen with uniform chars and color */
void e_cls(int frb, int chr)
{
 int i, j;

 for (j = 0; j < MAXSLNS; j++)
  for (i = 0; i < MAXSCOL; i++)
   e_pr_char(i, j, chr, frb);
}

/*
   write text string */
int e_puts(char *s, int xa, int ya, int frb)
{
 int i;

 if (xa >= MAXSCOL || ya > MAXSLNS)
  return(-1);
 for (i = 0; s[i] != '\0' && i < 2000; i++)
  e_pr_char(i + xa, ya, s[i], frb);
 return(0);
}

/* write text string (sic!, R.H.)
   - the characters between the bytes b2 and b2+n2 are drawn with color 'col2'
     the other characters in the string with color 'col'
   - one cell before the text is space with color 'col'
   - one cell after the text is space with color 'col'
   - color 'col3' is used in old style
   A character is what the shown-form rule gives: a letter with the marks
   typed after it is drawn in the one cell they share, a wide one in two, and
   a byte no terminal should be sent as the escape that stands for it. */
void e_pr_str(int x, int y, const char *str, int col, int b2, int n2, int col2,
  int col3)
{
 int at = 0, cells = 0, sw = 0;

 if (n2 < 0)
 {
  sw = 1; n2 = -n2;
 }
 e_pr_char(x-1, y, 32, col);
 while (str[at] != '\0')
 {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)str + at,
                                     WPE_SHOWN_UNIT_READ);
  int attr = (at >= b2 && at < b2+n2) ? col2 : col;

  cells += e_pr_shown_unit(x + cells, y, &u, attr);
  at += u.bytes;
 }
 e_pr_char(x+cells, y, 32, col);
 if (sw == 1 && WpeIsXwin())
#ifdef NEWSTYLE
  e_make_xrect(x-1, y, x+cells, y, 0);
#else
 {
  cells++;
  e_pr_char(x+cells, y, SCR, col3);
  for (; cells >= 0; cells--)
   e_pr_char(x+cells+MAXSCOL, y, SCD, col3);
 }
#endif
}

/**
 * e_pr_str_inside - Write a row of a framed box, between its two sides.
 * @left, @right: the columns of the box's sides; @y: the row; @str: the text,
 * with its own margins; @col: the colour.
 *
 * What the user gets: the box keeps both sides whatever the row holds.  The
 * cells from the left side to the right side are the text and then blanks, and
 * a text too long is cut before the right side.  e_pr_str blanks the cell before
 * and the cell after its text, which beside a frame is the frame.
 */
void e_pr_str_inside(int left, int right, int y, const char *str, int col)
{
 int x = left + 1, at = 0;

 while (str[at] != '\0' && x < right)
 {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)str + at,
                                     WPE_SHOWN_UNIT_READ);

  x += e_pr_shown_unit_in(x, y, &u, col, right - x);
  at += u.bytes;
 }
 for (; x < right; x++)
  e_pr_char(x, y, ' ', col);
}

/* - the characters between the bytes b2 and b2+n2 are drawn with color 'col2',
     the other characters in the string with color 'col'
   - the cells between bg and x are drawn with 'col'
   - the cells after the text up to nd are drawn with 'col'
*/
int e_pr_str_wsd(int x, int y, char *str, int col, int b2, int n2, int col2,
  int bg, int nd)
{
 int i, at = 0, cells = 0;

 for (i = bg; i < x; i++)
  e_pr_char(i, y, ' ', col);
 while (str[at] && x + cells <= nd)
 {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)str + at,
                                     WPE_SHOWN_UNIT_READ);
  int attr = (at >= b2 && at < b2+n2) ? col2 : col;
  int room = nd - (x + cells) + 1;

  cells += e_pr_shown_unit_in(x + cells, y, &u, attr, room);
  at += u.bytes;
 }
 for (i = x + cells; i <= nd; i++)
  e_pr_char(i, y, ' ', col);
#ifdef NEWSTYLE
 if (WpeIsXwin())
  e_make_xrect(bg, y, nd, y, 0);
#endif
 return(0);
}

int e_pr_str_scan(int x, int y, char *str, int col, int b2, int n2, int col2,
  int bg, int nd)
{
 /* Render key-hint labels (the bottom status bar) verbatim in every
    environment.  Historically the terminal path rewrote "Alt-X" -> "ESC-X"
    on the assumption that Alt was typed as an Esc prefix.  Modern terminals
    send real Alt (Esc+key together, decoded by ncurses), and a manually typed
    Esc prefix no longer works (a bare Esc opens the menu / closes a window),
    so the "ESC-" hint was misleading.  Show the real shortcut -- "Alt-X" --
    the same as the X11 build.  (On a bare Linux VT the kernel still grabs
    Alt-F1..F6 for VT switching; that is a console limitation, documented, not
    a label error -- use the menus there.) */
 return(e_pr_str_wsd(x, y, str, col, b2, n2, col2, bg, nd));
}

/*
   write string of numbers */
int e_pr_zstring(char *s, int x, int y, int n, int fb)
{
 int i, len = strlen(s);

 for (i = 0; i < n - len; i++)
  e_pr_char(x+i, y, ' ', fb);
 for(; i < n; i++)
  e_pr_char(x+i, y, s[i-n+len], fb);
#ifdef NEWSTYLE
 if (WpeIsXwin())
  e_make_xrect(x, y, x+n-1, y, 1);
#endif
 return(len);
}

/*
   Write the cells of a field's text, from its byte @n, in at most @max cells */
int e_schr_nchar(char *s, int x, int y, int n, int max, int frb)
{
 int col, pos;
 unsigned char *us = (unsigned char *)s;

 e_pr_char(x, y, ' ', frb);
 for (col = 1, pos = n; col < max-1 && us[pos] != '\0'; )
 {
  WpeShownUnit u = wpe_shown_cluster(us + pos, WPE_SHOWN_UNIT_READ);

  col += e_pr_shown_unit_in(x+col, y, &u, frb, max-1-col);
  pos += u.bytes;
 }
 for (; col < max; col++)
  e_pr_char(x+col, y, ' ', frb);
#ifdef NEWSTYLE
 e_make_xrect(x, y, x+max-1, y, 1);
#endif
 return(col);
}

/**
 * e_pr_nstr - Write a list row's text in @n - 1 cells, in the shown form.
 * @x, @y: the first cell; @n: the cells including the blank on either side;
 * @str: the text; @col, @col2: the colours of the text and of the fill.
 *
 * The one writer of a list row, the directory tree's branches included (they
 * are text): the cluster rule draws a name above ASCII, a letter with its
 * accents, a wide letter and a byte that is no character in the cells they
 * show in.
 */
void e_pr_nstr(int x, int y, int n, char *str, int col, int col2)
{
 e_pr_nstr_cut(x, y, n, str, col, col2, 0);
}

/**
 * e_pr_nstr_cut - e_pr_nstr, the first @cut cells of the row left blank.
 * @cut: the cells of a wide letter that a list scrolled sideways has cut
 * through: the part of it that is still in view is shown as blanks.
 */
void e_pr_nstr_cut(int x, int y, int n, char *str, int col, int col2, int cut)
{
 int at = 0, cells = cut, k;

 for (k = -1; k < cut; k++)
  e_pr_char(x+k, y, ' ', col);
 while (str[at] != '\0' && cells < n-1)
 {
  WpeShownUnit u = wpe_shown_cluster((const unsigned char *)str + at,
                                     WPE_SHOWN_UNIT_READ);

  cells += e_pr_shown_unit_in(x+cells, y, &u, col, n-1-cells);
  at += u.bytes;
 }
 if (cells < n-1)
  e_pr_char(x+cells, y, ' ', col);
 for (cells++; cells < n-1; cells++)
  e_pr_char(x+cells, y, ' ', col2);
}

/*
   Enter digits */
/**
 * e_pasted_control_byte - Is @c a control key a single-line field must drop
 * while a terminal paste streams?
 *
 * A paste (xterm mode 2004) delivers its text through the key reader, so a
 * trailing newline would confirm the dialog, a tab would move the focus and a
 * stray Esc would cancel it, all before the user has seen what landed in the
 * field.  Inside a one-line field only the printable characters are wanted.
 */
int e_pasted_control_byte(int c)
{
 if (c == WPE_CR || c == '\n' || c == WPE_TAB || c == WPE_BTAB)
  return 1;                       /* line ends and Tab: dropped as always, not counted */
 if (wpe_code_is_text(c))
  return 0;
 e_paste_left_out(1);             /* any other control byte: dropped and counted */
 return 1;
}

/* How many control bytes of the paste that streams were left out. */
static int e_paste_left_out_n = 0;

/* Whether the user changed the text of the field being edited, and whether such a text reached the field's caller. */
static int e_field_edit_now = 0;
static int e_field_edit_given = 0;

/**
 * e_field_note_edit - The user changed the field's text: typed, pasted, deleted, or took an earlier entry.
 *
 * What the user gets: what he typed counts as typed even when it reads the same as what the field showed.
 */
void e_field_note_edit(void)
{
 e_field_edit_now = 1;
}

/**
 * e_field_take_edit - Did the field hand over a text the user changed?  Asked once: the answer is forgotten.
 *
 * Return: 1 when it did; 0 when the user only looked, or left the change behind with Esc.
 */
int e_field_take_edit(void)
{
 int given = e_field_edit_given;

 e_field_edit_now = 0;
 e_field_edit_given = 0;
 return given;
}

/* What the words for a full input start with, and the room for them with the
   line about the bytes left out. */
#define E_INPUT_LIMIT_WORDS_HEAD " Input at its limit"
#define E_PASTE_BOTH_MAX 200

/**
 * e_paste_left_out - A reader that cannot hold a pasted control byte left it out.
 * @n: how many.
 *
 * What the user gets: a paste is text and never runs a command, so a control
 * byte in it (Ctrl-U, an Esc of a sequence, a NUL) is not taken as a key; a
 * window puts it in the text, and a field or the assistant's prompt, which
 * cannot hold it, leaves it out and the status row says how many when the
 * paste ends (e_paste_left_out_say).
 */
void e_paste_left_out(int n)
{
 e_paste_left_out_n += n;
}

/**
 * e_paste_left_out_say - The paste is over: say how many bytes it left out.
 *
 * Says nothing when none was left out.
 */
void e_paste_left_out_say(void)
{
 char line[128], both[E_PASTE_BOTH_MAX];
 const char *said;

 if (e_paste_left_out_n <= 0)
  return;
 WPE_FMT_SHOWN(line, "%d control byte%s of the paste left out", e_paste_left_out_n,
               e_paste_left_out_n == 1 ? "" : "s");
 wpe_ui_trace("paste: %s", line);
 e_paste_left_out_n = 0;
 said = e_status_held_begins(E_INPUT_LIMIT_WORDS_HEAD);
 if (said)          /* the paste was cut too: the limit first, then this */
 {
  WPE_FMT_SHOWN(both, "%s, %s", said, line);
  e_status_say_when_free(both);
 }
 else
  e_status_say_when_free(line);
}

/**
 * e_input_limit_words - The words that say a text input is full.
 * @buf: where to write them; @n: its size; @limit: the input's size in bytes.
 *
 * Every input that refuses a character for want of room says it with these
 * same words and its real size, so the user recognises the situation in a
 * dialog field, the assistant's input row and its composer alike.
 * Return: the length written, without the terminator.
 */
int e_input_limit_words(char *buf, size_t n, int limit)
{
 (void)wpe_fmt_shown(buf, n, E_INPUT_LIMIT_WORDS_HEAD " (%d bytes)", limit);
 return n > 0 ? (int)strlen(buf) : 0;
}

/* Room for the limit words and the largest number they carry. */
#define E_INPUT_LIMIT_WORDS_MAX 64

/**
 * e_input_limit_say - Say on the status row that a text input is full.
 * @limit: the input's size in bytes.
 *
 * A character typed or pasted past a field's room is dropped; without a word
 * the field just stops growing and the user wonders whether the keyboard or
 * the paste failed.  The words stay until the next key the user types, also
 * when a paste's note covers them meanwhile; while they stand they are not
 * said again, so a paste of thousands of bytes repaints the row once.
 */
void e_input_limit_say(int limit)
{
 char words[E_INPUT_LIMIT_WORDS_MAX];

 if (!WpeEditor || WpeEditor->mxedt < 0)
  return;
 e_input_limit_words(words, sizeof words, limit);
 if (e_status_held_is(words))
  return;
 e_status_say(WpeEditor->f[WpeEditor->mxedt], words);
 e_status_hold(words);
}

/**
 * e_field_is_pasted_break - Is @c a line break arriving inside a terminal paste?
 */
static int e_field_is_pasted_break(int c)
{
 extern int g_bracketed_paste;
 return g_bracketed_paste && (c == WPE_CR || c == '\n');
}

/**
 * e_field_insert - Put the @u8len bytes of @u8 into field text @tmp at @jc.
 * @l: the text's length, updated; @jc: the caret, updated; @max: the room.
 *
 * Return: 1 when the bytes went in, 0 when the field is full; then the user
 * is told on the status row instead of the character vanishing.
 */
static int e_field_insert(unsigned char *tmp, int *l, int *jc,
                          const unsigned char *u8, int u8len, int max)
{
 int i;

 if (*l + u8len > max)
 {
  e_input_limit_say(max);
  return(0);
 }
 for (i = *l; i >= *jc; i--) tmp[i+u8len] = tmp[i];
 for (i = 0; i < u8len; i++) tmp[*jc+i] = u8[i];
 *l += u8len;
 *jc += u8len;
 e_field_note_edit();
 return(1);
}

/**
 * e_field_replace_shown - What comes next replaces the text the field opened with, as the first letter does.
 * @tmp, @l, @jc: the field's text, length and caret.
 */
static void e_field_replace_shown(unsigned char *tmp, int *l, int *jc)
{
 if (*l > 0)
  e_field_note_edit();
 tmp[0] = '\0';
 *l = 0;
 *jc = 0;
}

/**
 * e_field_type_wide_char - Put a typed character above Latin-1 into a field.
 * @tmp, @l, @jc, @max: the field's text, length, caret and room.
 * @c: the character's codepoint.
 * @first: 1 when nothing was typed in the field yet; the character then
 *     replaces the text the field opened with, as a first letter does.
 */
static void e_field_type_wide_char(unsigned char *tmp, int *l, int *jc,
                                   int max, int c, int first)
{
 unsigned char u8[4];
 int u8len = e_dialog_encode_char(c, u8);

 if (first == 1)
  e_field_replace_shown(tmp, l, jc);
 e_field_insert(tmp, l, jc, u8, u8len, max);
}

/**
 * e_field_byte_at_column - Where the caret goes when a field is clicked.
 * @s: the field's text; @from: the byte the visible part starts at;
 * @len: the text's length; @col: the clicked column, 0 at the first letter.
 *
 * A letter such as the euro sign takes one column but three bytes, so the
 * column clicked is walked letter by letter: the caret lands before the
 * letter under the pointer, never inside its bytes, and what is typed next
 * goes there instead of breaking that letter.
 * Return: the byte offset of the caret, at most @len.
 */
static int e_field_byte_at_column(unsigned char *s, int from, int len, int col)
{
 int pos = from;
 int w = 0;

 while (pos < len && w < col)
 {
  int next = e_utf8_next(s, pos, len);

  w += e_utf8_visual_width(s, pos, next);
  pos = next;
 }
 return pos;
}

/**
 * e_field_digits_in - How many places of a number field's text hold digits.
 * @s: the field's text, blanks then digits; @max: its places.
 *
 * Return: the count, at least 1 (a field is never empty).
 */
static int e_field_digits_in(const char *s, int max)
{
 int blanks = 0;

 while (blanks < max - 1 && s[blanks] == ' ')
  blanks++;
 return max - blanks;
}

/**
 * e_field_key_is_dropped_char - Is @c a printable key a number field ignores?
 *
 * Any printable key that is not a digit: it changes nothing, and it must not
 * count as the first key either, or a stray '-' would make the next digit
 * append to the old number instead of replacing it.
 */
static int e_field_key_is_dropped_char(int c)
{
 return wpe_code_is_text(c) && !(c >= '0' && c <= '9');
}

/**
 * wpe_field_memory_forget - The user moves to the field: it starts fresh.
 * @m: the field's memory, or NULL.
 */
void wpe_field_memory_forget(WpeFieldMemory *m)
{
 if (m != NULL)
  memset(m, 0, sizeof *m);
}

/**
 * wpe_field_memory_keep - Remember how an edit stands when a resize ends it.
 * @m: the field's memory, or NULL; @fresh, @caret, @scroll: the state.
 */
static void wpe_field_memory_keep(WpeFieldMemory *m, int fresh, int caret, int scroll)
{
 if (m == NULL)
  return;
 m->known = 1;
 m->fresh = fresh;
 m->caret = caret;
 m->scroll = scroll;
}

/**
 * wpe_field_memory_go_on - The field opens with a text of the user's own, to go on with.
 * @m: the field's memory; @text: the text it opens with; @width: its columns.
 *
 * What the user gets: words that come back to him (a task he typed before
 * something else had to come first) stand in the field with the caret behind
 * them, and the first letter is added to them.  Text the editor offers is
 * replaced by the first letter instead, which is what a field does unasked.
 */
void wpe_field_memory_go_on(WpeFieldMemory *m, const char *text, int width)
{
 int l = (int)strlen(text);

 wpe_field_memory_keep(m, 0, l, wpe_fieldview_start_before((const unsigned char *)text, l, l, width));
}

/**
 * e_schreib_zif - Let the user type the digits of a number field.
 * @text: the field's digits, @max places and a terminator, edited in place.
 * @x, @y: where the field is on screen; @max: its places.
 * @ft, @fs: its colours while typing and as first drawn.
 *
 * The field only edits text: the number it holds is read back by the owner of
 * the field's type (e_number_field_accept), which knows the range and says
 * when the typed number cannot be used.  Esc returns without a word, and
 * every other key that is not a digit or an editing key returns as the key
 * that left the field.
 * @m: the field's memory, or NULL: a resize that interrupts the typing leaves
 * the next digit appended to what was typed, not replacing it.
 * Return: that key.
 */
int e_schreib_zif(char *text, int x, int y, int max, int ft, int fs, WpeFieldMemory *m)
{
#if  MOUSE
 extern struct mouse e_mouse;
#endif
 extern int g_bracketed_paste;      /* set while a terminal paste streams */
 int c, i, jc = max-1, nnum = e_field_digits_in(text, max);
 int first = 1;
 char *s = text;

 /* Taken on entry, the record left cleared (see e_schreib_leiste_lines): only a
    resize writes it again. */
 if (m != NULL && m->known)
 {
  WpeFieldMemory taken = *m;

  wpe_field_memory_forget(m);
  if (taken.caret >= 0 && taken.caret < max)
  {
   first = taken.fresh;
   jc = taken.caret;
  }
 }
 e_pr_char(x - 1, y, ' ', first ? fs : ft);
 e_pr_zstring(s, x, y, max, first ? fs : ft);
 e_pr_char(x + max, y, ' ', first ? fs : ft);
 fk_locate(x+jc, y);
 fk_cursor(1);
 /* `|| g_bracketed_paste` keeps the loop alive on an Esc byte arriving inside
    a terminal paste; the pasted digits are typed, the control bytes dropped. */
 while ((c = wpe_paint_field_getch()) != WPE_ESC || g_bracketed_paste)
 {
  if (c == 0)
   continue;          /* a notice the box threw away: it is no key, "first" stays */
  if (g_bracketed_paste && e_pasted_control_byte(c))
   continue;
  if (c == WPE_RESIZE)
  {
   wpe_field_memory_keep(m, first, jc, 0);
   return WPE_RESIZE;
  }
#if  MOUSE
  if (c < 0)
  {
   if (e_mouse.y == y && e_mouse.x >= x && e_mouse.x < x+max)
   {
    jc = e_mouse.x-x > max-nnum ? e_mouse.x-x : max-nnum;
   }
   else
    return(c);
  }
#endif
  if (c == CRI) {  if(jc < max-1) jc++;  }
  else if (c == CLE) {  if(jc > max-nnum) jc--;  }
  else if (c == POS1) jc = max-nnum;
  else if (c == ENDE) jc = max-1;
  else if (c == WPE_DC)
  {
   if (jc > max-nnum)
   {
    for (i = jc-1; i > 0; i--)
     s[i] = s[i-1];
    s[0] = 32;
    nnum--;
   }
  }
  else if (c == ENTF)
  {
   if (nnum == 1)
   {
    s[jc] = '0';
   }
   else if (jc < max)
   {
    for (i = jc; i > 0; i--)
     s[i] = s[i-1];
    s[0] = 32;
    nnum--;
   }
  }
  else if (first == 1 && c >='0' && c <= '9')
  {
   for (i = 0; i < max - 1; i++)
    s[i] = 32;
   s[i] = c;
   s[max] = '\0';
   nnum = 1;
  }
  else if (c >='0' && c <= '9')
  {
   for (i = 0; i < jc; i++)
    s[i] = s[i+1];
   s[jc] = c;
   if (nnum < max)
    nnum++;
  }
  else if (e_field_key_is_dropped_char(c))
   continue;           /* leaves the field as it was, "first" included */
  else if (c > 0)
   return(c);        /* the record was cleared on entry: a way out but a resize keeps nothing */
  if (jc > max -1)
   jc = max-1;
  else if (jc < max - nnum) jc = max-nnum;

  e_pr_char(x - 1, y, ' ', ft);
  e_pr_zstring(s, x, y, max, ft);
  e_pr_char(x + max, y, ' ', ft);
  fk_locate(x+jc, y);
  first = 0;
 }
 return(c);
}

/*
   write chars in text line */
int e_schreib_leiste(char *s, int x, int y, int n, int max, int ft, int fs)
{
 return(e_schreib_leiste_lines(s, x, y, n, max, ft, fs, 0, NULL));
}

/**
 * e_field_clipboard_len - The length of the text an Alt-paste puts in a field.
 * @fetch_selection: 1 to take what another application copied first, 0 to
 *     use the editor's clipboard as it is.
 *
 * Alt-Insert and an Alt middle click paste the system's selection when
 * another application owns it, so the length is read after the editor's
 * clipboard has been refilled with it; a length read before would cut the
 * pasted text or run past it.  Return: the bytes of the first line of the
 * editor's clipboard, which is what a one-line field takes.
 */
static int e_field_clipboard_len(int fetch_selection)
{
 if (fetch_selection)
  e_clip_pull_os_into_buffer(WpeEditor->f[0]);
 return(wpe_row_len(e_window_text(WpeEditor->f[0]), 0));
}

/**
 * e_field_paste_fit - How many bytes of the clipboard line a field has room for.
 * @text: the pasted line; @len: its bytes; @room: the free bytes in the field.
 *
 * A paste that does not fit stops before the first character that would run
 * past the field's end, so the field never ends in the first bytes of a
 * character, nor between a letter and the marks typed after it, and the text
 * it hands over stays valid UTF-8.
 * Return: the bytes to paste, at most @len and @room, ending between characters.
 */
static int e_field_paste_fit(const unsigned char *text, int len, int room)
{
 int used = 0;

 if (len <= room)
  return(len);
 while (used < len)
 {
  EUtf8Cluster c;
  int clen = e_utf8_cluster_at(text + used, len - used, &c);

  if (used + clen > room)
   break;
  used += clen;
 }
 return(used);
}

/**
 * e_field_paste_line - Paste the clipboard's first line into a field, at its caret.
 * @tmp, @l, @jc, @max: the field's text, length, caret and room.
 * @len: the bytes of the line, as e_field_clipboard_len() gave them.
 * @replaces: 1 while the field shows the text it opened with: the paste then
 *     takes its place, as a first letter does.
 */
static void e_field_paste_line(unsigned char *tmp, int *l, int *jc, int max,
                               int len, int replaces)
{
 int i;

 if (replaces)
  e_field_replace_shown(tmp, l, jc);
 len = e_field_paste_fit(wpe_row_bytes(e_window_text(WpeEditor->f[0]), 0, NULL), len, max - *l);
 for (i = *l; i >= *jc; i--)
  tmp[i+len] = tmp[i];
 for (i = *jc; i < *jc + len; i++)
  tmp[i] = wpe_row_byte(e_window_text(WpeEditor->f[0]), 0, i - *jc);
 *jc += len;
 *l += len;
 if (len > 0)
  e_field_note_edit();
}

/**
 * e_field_take_pasted_break - Keep a pasted line break in a field that hands
 * multi-line pastes over.
 * @tmp, @l, @jc, @max: the field's text, length, caret and room.
 *
 * The break goes into the text as '\n', so the text keeps its lines, and the
 * terminal is asked to report the end of the paste as a key: the field then
 * gives the whole paste to whatever can hold lines.  Return: 1 when kept.
 */
static int e_field_take_pasted_break(unsigned char *tmp, int *l, int *jc,
                                     int max)
{
 static const unsigned char lf = '\n';

 if (!e_field_insert(tmp, l, jc, &lf, 1, max))
  return(0);
 g_paste_end_wanted = 1;
 return(1);
}

/**
 * e_field_show_text - Draw a field's text, its edge marks and its caret.
 * @tmp: the text; @x, @y: the field's place; @n: its width; @ja: the first
 * byte shown; @jc: the caret's byte; @l: the text's bytes; @ft, @fs: the
 * colours of text and of a prefilled text not yet changed; @first: non-zero
 * while the text is still the prefilled one.
 *
 * The one drawing the field's loop and its return from desk work share, so the
 * field the user was typing in looks the same after a notice as before it.
 */
static void e_field_show_text(unsigned char *tmp, int x, int y, int ja,
                              int jc, int l, int n, int ft, int fs, int first)
{
 int vcur = e_utf8_visual_width(tmp, ja, jc);

 e_schr_nchar(tmp, x, y, ja, n, first ? fs : ft);
 e_pr_char(x, y, ja > 0 ? MCL : ' ', ft);
 e_pr_char(x+n-1, y, wpe_fieldview_goes_on(tmp, l, ja, n) ? MCR : ' ', ft);
 fk_locate(x+vcur+1, y);
#ifdef NEWSTYLE
 e_make_xrect(x, y, x+n-1, y, 1);
#endif
}

/**
 * e_field_give_back - Hand the edited text of a field back to its caller.
 * @s: the caller's field, @max + 1 bytes; @tmp: the edited copy; @max: the
 * field's room, as e_schreib_leiste_lines was given it.
 *
 * What the user gets: the text lands in the field whole, and never past its
 * end, whatever the copy holds.
 */
static void e_field_give_back(char *s, const unsigned char *tmp, int max)
{
 size_t n = strlen((const char *)tmp);

 if (n > (size_t)max)
  n = (size_t)max;
 memcpy(s, tmp, n);
 s[n] = '\0';
 if (e_field_edit_now)
  e_field_edit_given = 1;
}

/**
 * e_schreib_leiste_lines - Edit a one-line text field.
 * @lines_key: the key to return when a terminal paste brought line breaks,
 *     0 to drop them as a one-line field always did.
 *
 * A one-line field cannot show lines, so a pasted text with line breaks used
 * to run its lines together.  A field with a @lines_key keeps the breaks and,
 * when the paste ends, returns @lines_key with the whole text, so its dialog
 * can open an editor that holds lines (the assistant's composer).
 *
 * A text already longer than @max is never edited: the call returns WPE_ESC
 * with the text untouched, so a caller that hands over more than its field
 * holds loses nothing and overruns nothing.
 *
 * @m is the field's memory, or NULL for a field with none.  What the user gets: a user who resizes the screen while typing in a field
 * finds the field as it was, the text typed so far, the caret where it was
 * and the next letter added to the text.  Whether the first letter replaces
 * the whole text is a fact of the field, set when the user moves to it, and
 * cleared by the first key that edits or moves in it; drawing the box again
 * changes nothing.  Any way out of the field other than a resize forgets it.
 */
int e_schreib_leiste_lines(char *s, int x, int y, int n, int max, int ft,
                           int fs, int lines_key, WpeFieldMemory *m)
{
#if  MOUSE
 extern struct mouse e_mouse;
#endif
 extern int g_bracketed_paste;      /* set while a terminal paste streams */
 int c, i, ja = 0, jc, l = strlen(s);
 int sond = 0, first = 1, pasted_lines = 0;
 unsigned char *tmp = MALLOC(max+1);
 int vcur, left_mark, right_mark;
 WpeFieldMemory taken = { 0, 0, 0, 0 };

 if (wpe_field_take(s, (char *)tmp, (size_t)max + 1))
 {
  /* A text longer than the field is not edited in a cut copy: the field is
     left as it was, as if the user had pressed Esc. */
  FREE(tmp);
  return(WPE_ESC);
 }
 fk_cursor(1);
 jc = l;
 vcur = e_utf8_visual_width(tmp, 0, jc);
 if (vcur > n-3) jc = 0;
 /* The memory is taken on entry and the field's record is left forgotten: the
    record may lie in a window's own block, which desk work may free while the
    field waits, so it is written again only on the ways out that keep the
    window (a resize) and never on the one that says it may be gone. */
 if (m != NULL && m->known)
 {
  taken = *m;
  wpe_field_memory_forget(m);
  if (taken.caret <= l && taken.scroll <= l)
  {
   first = taken.fresh;           /* the edit a resize interrupted goes on */
   jc = taken.caret;
   ja = wpe_fieldview_first_shown(tmp, l, taken.scroll, jc, n);    /* the field may be narrower now */
  }
 }
 e_schr_nchar(tmp, x, y, ja, n, first ? fs : ft);
 left_mark = (ja > 0 ? MCL : ' ');
 right_mark = (ja > 0 && wpe_fieldview_goes_on(tmp, l, ja, n) ? MCR : ' ');
 e_pr_char(x, y, left_mark, ft);
 e_pr_char(x+n-1, y, right_mark, ft);
 vcur = e_utf8_visual_width(tmp, ja, jc);
 fk_locate(x+vcur+1, y);
#ifdef NEWSTYLE
 e_make_xrect(x, y, x+n-1, y, 1);
#endif
 /* `|| g_bracketed_paste` keeps the loop alive on an Esc byte arriving inside a
    terminal paste (mode 2004); such control bytes are swallowed just below so a
    pasted API key -- or any text ending in a newline -- inserts its printable
    characters without confirming, cancelling or navigating the dialog. */
 while ((c = wpe_paint_field_panel_getch()) != WPE_ESC || g_bracketed_paste)
 {
  if (c == 0)
  {
   /* Desk work ran over the field: it is as the user left it, "first"
      included, so what was typed goes on and a prefilled text is still
      replaced by the first letter. */
   fk_cursor(1);
   e_field_show_text(tmp, x, y, ja, jc, l, n, ft, fs, first);
   continue;
  }
  if (c == WPE_TOP_CHANGED)
  {
   /* The window the field belongs to is no longer in front, and may be
      gone: nothing is written to the caller's text, nor to the field's
      record (it was cleared on entry). */
   FREE(tmp);
   fk_cursor(0);
   return c;
  }
  if (c == WPE_PASTE_END && pasted_lines)
  {
   e_field_give_back(s, tmp, max);   /* the paste had lines: hand the whole text over */
   FREE(tmp);
   fk_cursor(0);
   return(lines_key);
  }
  if (lines_key && e_field_is_pasted_break(c))
  {
   if (e_field_take_pasted_break(tmp, &l, &jc, max))
    pasted_lines = 1;
   first = 0;
   continue;
  }
  if (g_bracketed_paste && e_pasted_control_byte(c))
   continue;             /* a single-line field drops pasted line breaks/tabs */
  if (c == WPE_RESIZE)
  {
   e_field_give_back(s, tmp, max);
   wpe_field_memory_keep(m, first, jc, ja);
   FREE(tmp);
   fk_cursor(0);
   return WPE_RESIZE;
  }
#if  MOUSE
  if (c < 0)
  {
   if (e_mouse.y == y && e_mouse.x > x && e_mouse.x < x+n)
   {
    jc = e_field_byte_at_column(tmp, ja, l, e_mouse.x - x - 1);
    if (c == -2)
    {
     int len;
     if (e_click_modifiers() & E_MOUSE_MOD_ALT)
      len = e_field_clipboard_len(1);
     else
      len = e_field_clipboard_len(0);
     if (!e_hold_until_release("a click that pastes into a field"))
      continue;          /* the click is not the user's: nothing is pasted */
     e_field_paste_line(tmp, &l, &jc, max, len, first == 1);
    }
   }
   else
   {
    if (c > -4) e_field_give_back(s, tmp, max);
    FREE(tmp);
    fk_cursor(0);
    return(c);
   }
  }
#endif
  if (e_field_key_is_text(c))
   e_field_type_wide_char(tmp, &l, &jc, max, c, first);
  else if (c == CRI || (!sond && c == CtrlF)) {  if(jc < l) jc = e_utf8_next(tmp, jc, l);  }
  else if (c == CLE || (!sond && c == CtrlB)) {  if(jc > 0) jc = e_utf8_prev(tmp, jc, l);  }
  else if (c == CCLE && jc > 0) jc = e_su_rblk(jc, tmp);
  else if (c == CCRI && jc < l) jc = e_su_lblk(jc, tmp);
  else if (c == POS1 || (!sond && c == CtrlA)) jc = 0;
  else if (c == ENDE || (!sond && c == CtrlE)) jc = l;
  else if (c == AltJ || c == F9) sond = !sond;
  else if (c == PASTE || c == ShiftEin || c == CtrlV || c == AltEin)
  {
   int len;
   if (c == AltEin)
    len = e_field_clipboard_len(1);
   else
    len = e_field_clipboard_len(0);
   e_field_paste_line(tmp, &l, &jc, max, len, first == 1);
  }
  else if (c == WPE_DC && !sond)
  {
   if (jc > 0)
   {
    int prev = e_utf8_prev(tmp, jc, l);
    int clen = jc - prev;
    for (i = prev; i <= l - clen; i++)
     tmp[i] = tmp[i+clen];
    jc = prev;
    l -= clen;
    e_field_note_edit();
   }
  }
  else if (c == ENTF || (!sond && c == CtrlD))
  {
   if (jc < l)
   {
    EUtf8Cluster dc;
    int clen = e_utf8_cluster_at(tmp + jc, l - jc, &dc);
    for (i = jc; i <= l - clen; i++)
     tmp[i] = tmp[i+clen];
    l -= clen;
    e_field_note_edit();
   }
  }
  else if (!sond && c == CtrlT)
  {
   c = e_su_lblk(jc, tmp) - jc;
   {
    for (i = jc; i <= l-c; i++)
     tmp[i] = tmp[i+c];
    l -= c;
   }
   if (c > 0)
    e_field_note_edit();
  }
  else if (!sond && c == CtrlO)
  {
   if ((c = wpe_paint_letter_getch()) != CtrlT && e_toupper(c) != 'T') continue;
   c = jc - e_su_rblk(jc, tmp);
   {
    for( i = jc-c; i <= l-c; i++)
    tmp[i] = tmp[i+c];
    jc -= c;
    l -= c;
    if (c > 0)
     e_field_note_edit();
   }
  }
  else if (first == 1 &&
    ((c != WPE_CR && c != CtrlP && c != CtrlN && c != WPE_TAB &&
    c != WPE_BTAB) || sond) && wpe_code_is_control(c))
  {
   int u8len = e_dialog_encode_char(c, tmp);
   tmp[u8len] = '\0';
   l = u8len;
   jc = u8len;
   e_field_note_edit();
  }
  else if (((c != WPE_CR && c != WPE_TAB && c != WPE_BTAB && c != CtrlP &&
    c != CtrlN ) || sond) && wpe_code_is_control(c))
  {
   unsigned char u8[4];
   int u8len = e_dialog_encode_char(c, u8);
   e_field_insert(tmp, &l, &jc, u8, u8len, max);
  }
  else if (c > 0)	
  { 
   if (c != WPE_ESC) e_field_give_back(s, tmp, max);
   FREE(tmp);fk_cursor(0);
   if (c == CtrlP) c = CUP;
   else if (c == CtrlN) c = CDO;
   return(c);
  }
  ja = wpe_fieldview_first_shown(tmp, l, ja, jc, n);
  first = 0;
  e_field_show_text(tmp, x, y, ja, jc, l, n, ft, fs, first);
 }
 /* Esc: the field is left as it was and its working copy goes, as on every
    other way out, so a dialog closed with Esc costs no memory. */
 FREE(tmp);
 fk_cursor(0);
 return(c);
}

/**
 * e_number_field_largest - The biggest number a field of @max digits can show.
 * @max: how many digit places the field has on screen.
 *
 * A field of three places shows up to 999, so a larger value is cut to that
 * instead of spilling past the field's frame.  A field of ten places or more,
 * such as the one in Go to Line, holds every value an int can have, so the
 * number is shown whole and the editor never computes 10 to the power of
 * @max, which no int can hold.
 * Return: the largest value to draw, at most INT_MAX.
 */
static int e_number_field_largest(int max)
{
 int i, largest = 0;

 for (i = 0; i < max; i++)
 {
  if (largest > (INT_MAX - 9) / 10)
   return INT_MAX;
  largest = largest * 10 + 9;
 }
 return largest;
}

int e_schr_nzif(int num, int x, int y, int max, int col)
{
 char *str = MALLOC((max+1)*sizeof(char));
 int largest = e_number_field_largest(max);

 if (num > largest)
  num = largest;
 e_pr_char(x - 1, y, ' ', col);
 e_pr_zstring(WpeNumberToString(num, max, str), x, y, max, col);
 e_pr_char(x + max, y, ' ', col);
 FREE(str);
 return(0);
}

