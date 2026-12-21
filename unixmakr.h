/* unixmakr.h						  */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#ifdef NOSTRSTR
char *strstr(char *s1, char *s2);
char *getcwd(char *dir, int n);
#endif

/* A terminal write counts one for the screen's owner (we_grid.h), so a
   paint that goes round the cells is still seen. */
#ifdef NCURSES
#define e_putp(s) (wpe_paint_writes++, 1)
#else
#define e_putp(s) (wpe_paint_writes++, tputs((s), 1, fk_u_putchar))
#endif

extern int cur_on;

#ifdef DEFPGC
#define getc(fp) fgetc((fp))
#endif
#ifdef NCURSES
#define fk_getch() getch()
#else
#ifdef HAVE_LIBGPM
#define fk_getch() Gpm_Getc(stdin)
#else
#define fk_getch() fgetc(stdin)
#endif
#endif
#define WpeExit(n) e_exit((n))

extern char *cur_rc, *cur_vs, *cur_nvs, *cur_vvs;
extern char *att_no, *att_so, *att_ul, *att_rv, *att_bl, *att_dm, *att_bo;
extern int cur_x, cur_y;
extern char *user_shell;

extern char *ctree[5];

/*
 * Screen buffer: cchar_t based (Gold Standard UTF-8 support).
 * Each cell stores one wide character + attributes.
 * 1 cell = 1 visual column on screen.
 * The grid's size and planes (SCREENCELL, MAXSCOL, MAXSLNS, schirm,
 * altschirm, extbyte, altextbyte) belong to we_grid.c.
 */
#include <wchar.h>
#include "we_grid.h"
#include "we_paint.h"
#include "we_shown.h"

#define SCHIRM_INBOUNDS(x, y) \
 ((unsigned)(x) < (unsigned)MAXSCOL && (unsigned)(y) < (unsigned)MAXSLNS)

/* The one write of a cell's character, for every text and every backend: a
   character that reorders the text around it is stored as its stand-in, so
   no display is ever sent it (wpe_shown_cell_char). */
#define e_pr_char(x, y, c, frb) do { \
 if (SCHIRM_INBOUNDS(x, y)) { \
  int _sc_i = (y) * MAXSCOL + (x); \
  schirm[_sc_i].ch = wpe_shown_cell_char(c); \
  schirm[_sc_i].attr = (frb); \
  schirm[_sc_i].flags = 0; \
  wpe_paint_cells++; \
 } } while(0)

#define e_gt_flags(x, y) \
 (SCHIRM_INBOUNDS(x, y) ? schirm[(y) * MAXSCOL + (x)].flags : 0)
#define e_pt_flags(x, y, f) do { \
 if (SCHIRM_INBOUNDS(x, y)) schirm[(y) * MAXSCOL + (x)].flags = (f); \
 } while(0)

#define e_gt_char(x, y) \
 (SCHIRM_INBOUNDS(x, y) ? schirm[(y) * MAXSCOL + (x)].ch : ' ')
#define e_gt_col(x, y) \
 (SCHIRM_INBOUNDS(x, y) ? schirm[(y) * MAXSCOL + (x)].attr : 0)
#define e_pt_col(x, y, c) do { \
 if (SCHIRM_INBOUNDS(x, y)) { \
  schirm[(y) * MAXSCOL + (x)].attr = (c); \
  wpe_paint_cells++; \
 } } while(0)

/* --- Truecolor semantic-token overlay (1.6.6) -------------------------------
 * A cell attribute is normally 0..255: high nibble = background index, low
 * nibble = foreground index (each 0..15).  An LSP semantic token that wants a
 * 24-bit colour the 16-colour palette cannot express (the headline case:
 * methods want orange, which the 16 colours lack) sets ATTR_TC and stores the
 * truecolor SLOT (resolved to RGB by e_lsp_sem_slot_rgb in we_lsp.c) in bits
 * 8..11.  The low byte still holds a valid 16-colour fallback, so any code path
 * that ignores the flag -- or a terminal that cannot do 24-bit -- renders a
 * sensible approximation.  ATTR_BASE() is that 8-bit fallback: EVERY consumer
 * doing /16 or %16 colour arithmetic must mask through it so the flag bit never
 * corrupts the background index. */
#define ATTR_TC            0x1000
#define ATTR_TC_SLOT_SHIFT 8
#define ATTR_BASE(a)       ((a) & 0xFF)
#define ATTR_IS_TC(a)      (((a) & ATTR_TC) != 0)
#define ATTR_TC_SLOT(a)    (((a) >> ATTR_TC_SLOT_SHIFT) & 0x0F)
#define ATTR_TC_MAKE(slot, base16) \
 (ATTR_TC | (((slot) & 0x0F) << ATTR_TC_SLOT_SHIFT) | ((base16) & 0xFF))

/*  Pointer to functions for function calls  */

#define fk_locate(x, y) (*fk_u_locate)(x, y)
#define fk_cursor(x) (*fk_u_cursor)(x)
#define fk_cursor_shown() (*fk_u_cursor_shown)()
#define e_refresh() wpe_paint_flush()
#define e_getch() (*e_u_getch)()
#define fk_putchar(c) (wpe_paint_writes++, (*fk_u_putchar)(c))
#define e_d_switch_out(c) (*e_u_d_switch_out)(c)
#define e_switch_screen(sw) (*e_u_switch_screen)(sw)
#define e_deb_out(f) (*e_u_deb_out)(f)
#define e_palette_rgb(idx, rgb) (*e_u_palette_rgb)(idx, rgb)
#define e_focus_editor() (*e_u_focus_editor)()
#define e_raise_editor() (*e_u_raise_editor)()

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  bioskey - Get the status of shift, alt, and control keys.

    Returns: A bit field of the following info
      Bit  Information
       3   Alt key
       2   Control key
       1   Left shift
       0   Right shift
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */
#define bioskey() (*u_bioskey)()
#define e_sys_ini() (*e_u_sys_ini)()
#define e_sys_end() (*e_u_sys_end)()
#define e_frb_menue(sw, parent, f, md) (*e_frb_u_menue)(sw, parent, f, md)
#define e_pr_col_kasten(xa, ya, x, y, f, sw) \
		(*e_pr_u_col_kasten)(xa, ya, x, y, f, sw)
#define e_s_clr(f, b) (*e_s_u_clr)(f, b)
#define e_n_clr(fb) (*e_n_u_clr)(fb)

#define REALLOC(p, n) realloc((p), (n))
#define MALLOC(n) malloc(n)
#define FREE(n) free(n)

#define sc_txt_1(f) { if(f->c_sw) f->c_sw = e_sc_txt(f->c_sw, e_window_text(f)); }

#define sc_txt_2(f) 							\
{   if(f->c_sw) 							\
    {	if(e_window_screen(f)->mark_begin.y == e_window_screen(f)->mark_end.y) \
        e_sc_nw_txt(e_window_screen(f)->mark_end.y, e_window_text(f), 0); \
	else								\
	{  f->c_sw = REALLOC(f->c_sw, e_window_text(f)->mx.y * sizeof(int)); \
	   f->c_sw = e_sc_txt(f->c_sw, e_window_text(f));		\
	}								\
    }									\
}
#define sc_txt_3(y, b, sw) {  if(b->f->c_sw) e_sc_nw_txt(y, b, sw);  }
#define sc_txt_4(y, b, sw)						\
{  if(b->f->c_sw && !b->covered) e_sc_nw_txt(y, b, sw);  }

