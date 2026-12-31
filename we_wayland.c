/* we_wayland.c -- native Wayland backend for xwpe (graphical mode).
 *
 * xwpe's GUI runs on one of two graphical backends, chosen once at startup by
 * e_pick_gfx_backend() in we_unix.c: the long-standing Xlib backend
 * (we_xterm.c, which also covers XWayland) or this native Wayland client.
 * Both feed the same SCREENCELL grid through the same Cairo+Pango glyph
 * renderer; only the windowing and input transport differ.
 *
 * Wayland exposes no server-side font protocol, so every glyph is rendered
 * client-side into a wl_shm buffer via Cairo -- the very path the X11 backend
 * already uses, minus the X server.
 *
 * Bring-up is phased: this file currently stands up the window (registry,
 * compositor, wl_shm, xdg-shell toplevel) and paints a frame.  The renderer
 * (we_render_wayland.c) and the keyboard/pointer pumps arrive next; until the
 * native surface is interactive, WpeWaylandInit() returns non-zero so the
 * caller falls back to the X11/XWayland backend and `xwpe` stays fully usable,
 * unless the user forced XWPE_BACKEND=wayland: then the start is refused
 * with the reason (we_unix.c, e_gfx_start_x11).
 */

#ifdef HAVE_WAYLAND

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <sys/mman.h>
#include <stdint.h>
#include "we_platform.h"     /* timerfd: configure builds this file only where it exists */

#include <poll.h>
#include <wayland-cursor.h>
#include "edit.h"            /* SCREENCELL, schirm/altschirm, MAXSCOL/MAXSLNS,
                                e_gt_char/e_gt_col, the ATTR_ and CELL_ macros
                                (unixmakr.h), the e_u_ and fk_u_ function-pointer
                                slots, MCI/MCA/RD/RE/WBT/ctree, WpeEditor, cur_x,
                                WpeNullFunction/WpeZeroFunction */
#include "we_render.h"
#include "we_wayland.h"
#include "we_wlframe.h"     /* the one owner of the surface's size and commits */
#include "we_wlsock.h"      /* the one owner of reading the socket */
#include "we_fdloop.h"
#include "we_layout.h"
#include "we_clip.h"        /* e_clip_os_set / e_clip_os_get function pointers */
#include "we_cancel.h"      /* Esc stops a paste that waits for its owner */
#include "we_trace.h"
#include "we_paint.h"       /* wpe_ui_trace */
#include "we_endwork.h"     /* wpe_endwork_asking: a close while the question is open */
#include "we_keymap.h"      /* the key table: keysyms to editor keys */
#include "we_wlkeys.h"      /* the one owner of the keys the compositor delivered */
#include "we_wlim.h"        /* the one owner of dead keys and Compose sequences */
#include "we_wlaxis.h"      /* the one owner of scroll events becoming wheel steps */
#include "we_fmt.h"         /* the owner of a sentence written into storage */

extern int e_codepoint_to_utf8(int cp, unsigned char *out);  /* we_edit.c */
/* The display's own flushes show what is already on the screen: they are not
   content and are not asked of the owner (we_paint.h). */
#undef e_refresh
#define e_refresh() (*e_u_refresh)()

/* Toolkit-agnostic backend functions reused as-is (audited: they touch only
   schirm / editor globals, never Xlib).  K&R empty-paren externs slot into the
   editor's function pointers without signature friction (-std=gnu17). */
extern int  fk_x_cursor_shown(void);
extern int  fk_x_locate(), fk_x_cursor(),fk_x_putchar(), x_bioskey();
extern int  e_x_sys_ini(), e_x_sys_end(), e_x_system();
extern int  e_t_deb_out();
extern void e_setlastpic();
extern int  old_cursor_x, old_cursor_y;   /* defined in we_xterm.c */
extern struct mouse e_mouse;              /* defined in we_main.c   */

static const char *g_wl_uidump;   /* XWPE_WL_UIDUMP: dump an editor frame to PPM */
static int g_wl_dump_after;       /* XWPE_WL_UIDUMP_AFTER: dump after N keys read */
static int g_wl_keys_seen;        /* keys returned to the editor so far          */

/* Pointer state, maintained from wl_pointer events (Wayland has no synchronous
   pointer query like X11's XQueryPointer).  Button mask uses xwpe's codes:
   left=1, middle=2, right=4 -- the values fk_mouse / e_w_getch hand the editor. */
#ifndef BTN_LEFT
#define BTN_LEFT   0x110
#define BTN_RIGHT  0x111
#define BTN_MIDDLE 0x112
#endif
static int g_ptr_px, g_ptr_py;    /* last pointer position, pixels        */
static int g_ptr_btn;             /* currently-held xwpe button mask      */
static uint32_t g_ptr_press_heard; /* the server's time of the last press, 0 before any */
/* The clicks and wheel steps heard and not yet taken, oldest first, as X11
   keeps its ButtonPress events in the order the server sent them.  A code is
   -bit for a press or WPE_SCROLL_UP / WPE_SCROLL_DOWN for a wheel step; the
   cell and the modifiers are those of the moment it was heard, so a click
   and a wheel step in one dispatch each act where they were made.  The queue
   grows from WL_PTR_FIFO_START events by doubling, up to WL_PTR_FIFO_MAX, as
   the key queue does (we_wlkeys.c) and Xlib's own queue does: a wheel rolled
   or a mouse clicked faster than the editor reads keeps every gesture, and
   the view a burst scrolls is the view the same gestures one after the other
   scroll.  At the ceiling, or when the system gives no block, the newest
   event is dropped (and traced): the oldest were made first and the user's
   earlier gestures are the ones he is waiting on. */
#define WL_PTR_FIFO_START 16
#define WL_PTR_FIFO_MAX 1024
typedef struct WlPtrEvent
{
 int code;
 int x, y;                        /* the cell, as e_mouse.x / e_mouse.y */
 int k;                           /* the modifiers, as e_mouse.k */
 uint32_t time;                   /* the server's time of a press, else 0 */
 long keys_ahead;                 /* keys accepted before it: it is read once
                                     that many have left the key queue */
 int let_go;                      /* a press whose release was heard */
 int let_go_px, let_go_py;        /* ... at this pixel */
 int after_let_go;                /* made after the press the reader has in
                                     hand was released: no hold drops it */
} WlPtrEvent;
/* The press the reader took last, the one a hold waits on. */
static WlPtrEvent g_ptr_taken;
static WlPtrEvent *g_ptr_fifo;    /* the waiting events, oldest at the head  */
static int g_ptr_fifo_capacity;   /* events the block g_ptr_fifo is holds    */
static int g_ptr_fifo_head;       /* index of the oldest event */
static int g_ptr_fifo_count;      /* events waiting */

/**
 * wl_ptr_fifo_slot - The block index of the event @at places from the oldest.
 */
static int wl_ptr_fifo_slot(int at)
{
 return (g_ptr_fifo_head + at) % g_ptr_fifo_capacity;
}

/**
 * wl_ptr_fifo_clear - Forget every click and wheel step not yet taken.
 *
 * What the user gets: a click handled by a drag loop, or heard while the
 * display was lost, is not also given to the key reader afterwards.
 */
static void wl_ptr_fifo_clear(void)
{
 g_ptr_fifo_head = 0;
 g_ptr_fifo_count = 0;
}

/**
 * wl_ptr_fifo_next_capacity - The size the queue grows to from its present
 * one.
 */
static int wl_ptr_fifo_next_capacity(void)
{
 if (g_ptr_fifo_capacity == 0)
  return WL_PTR_FIFO_START;
 return g_ptr_fifo_capacity * 2;
}

/**
 * wl_ptr_fifo_grow - Make room for one more click or wheel step.
 *
 * Copies the waiting events, oldest first, to the front of a bigger block.
 * Return: 1 when there is room now, 0 at the ceiling or when the system
 * refused the block (the queue is then as it was).
 */
static int wl_ptr_fifo_grow(void)
{
 WlPtrEvent *bigger;
 int want = wl_ptr_fifo_next_capacity();
 int i;

 if (want > WL_PTR_FIFO_MAX)
  return 0;
 bigger = malloc((size_t)want * sizeof *bigger);
 if (bigger == NULL)
  return 0;
 for (i = 0; i < g_ptr_fifo_count; i++)
  bigger[i] = g_ptr_fifo[wl_ptr_fifo_slot(i)];
 free(g_ptr_fifo);
 g_ptr_fifo = bigger;
 g_ptr_fifo_capacity = want;
 g_ptr_fifo_head = 0;
 return 1;
}

/**
 * wl_ptr_fifo_push - Keep a click or wheel step behind those already heard.
 * @ev: the event, with the cell and modifiers it was made with.
 *
 * What the user gets: the gestures that reach the editor in one dispatch (a
 * click and a wheel step, a wheel rolled flat out) are all acted on, in
 * order.  Past WL_PTR_FIFO_MAX waiting events the new one is dropped.
 */
static void wl_ptr_fifo_push(const WlPtrEvent *ev)
{
 if (g_ptr_fifo_count == g_ptr_fifo_capacity && !wl_ptr_fifo_grow())
 {
  WPE_TRACE("wayland", "pointer queue full: dropped code=%d\n", ev->code);
  return;
 }
 g_ptr_fifo[wl_ptr_fifo_slot(g_ptr_fifo_count)] = *ev;
 g_ptr_fifo_count++;
}

/**
 * wl_ptr_fifo_pop - Take the oldest click or wheel step.
 * @ev: receives it, and its cell and modifiers are put in e_mouse.
 *
 * Return: 1 when there was one, 0 when the queue is empty.
 */
static int wl_ptr_fifo_pop(WlPtrEvent *ev)
{
 if (g_ptr_fifo_count == 0)
  return 0;
 *ev = g_ptr_fifo[wl_ptr_fifo_slot(0)];
 g_ptr_fifo_head = wl_ptr_fifo_slot(1);
 g_ptr_fifo_count--;
 e_mouse.x = ev->x;
 e_mouse.y = ev->y;
 e_mouse.k = ev->k;
 e_mouse.b = (ev->code < 0) ? -ev->code : 0;   /* a button press: its bits negated */
 e_click_stamp(&e_mouse.when, ev->time);
 if (ev->code < 0)
  g_ptr_taken = *ev;
 return 1;
}

/**
 * wl_ptr_press_waits_release - Is this a press of @bit not yet let go?
 */
static int wl_ptr_press_waits_release(const WlPtrEvent *ev, int bit)
{
 return ev->code == -bit && !ev->let_go;
}

/**
 * wl_ptr_note_let_go - Keep where the button @bit came up with its press.
 * @px, @py: the pointer's pixel at the release.
 *
 * What the user gets: a click ends where it was made, although the editor
 * reads it after the pointer has gone on.
 */
static void wl_ptr_note_let_go(int bit, int px, int py)
{
 WlPtrEvent *press = NULL;
 int i;

 for (i = g_ptr_fifo_count - 1; i >= 0 && press == NULL; i--)
  if (wl_ptr_press_waits_release(&g_ptr_fifo[wl_ptr_fifo_slot(i)], bit))
   press = &g_ptr_fifo[wl_ptr_fifo_slot(i)];
 if (press == NULL && wl_ptr_press_waits_release(&g_ptr_taken, bit))
  press = &g_ptr_taken;
 if (press == NULL)
  return;
 press->let_go = 1;
 press->let_go_px = px;
 press->let_go_py = py;
}

/**
 * wl_ptr_fifo_drop_held - Drop what was made while the button was held: a
 * second button, a wheel step.  What came after its release stays.
 * Return: non-zero when something was dropped.
 */
static int wl_ptr_fifo_drop_held(void)
{
 int i;
 int kept = 0;
 int had = g_ptr_fifo_count;

 for (i = 0; i < had; i++)
  if (g_ptr_fifo[wl_ptr_fifo_slot(i)].after_let_go)
   g_ptr_fifo[wl_ptr_fifo_slot(kept++)] = g_ptr_fifo[wl_ptr_fifo_slot(i)];
 g_ptr_fifo_count = kept;
 return kept != had;
}

/**
 * fk_w_hold_let_go - Where the button was let go, as its release said.
 * @button: the button pressed; g[2], g[3] take the place in eighths of a cell.
 */
static EHoldLetGo fk_w_hold_let_go(int button, int g[])
{
 if (g_ptr_taken.code != -button || !g_ptr_taken.let_go ||
     !WpeRender.font_width || !WpeRender.font_height)
  return E_HOLD_STILL_HELD;
 g[2] = (g_ptr_taken.let_go_px * 8) / WpeRender.font_width;
 g[3] = (g_ptr_taken.let_go_py * 8) / WpeRender.font_height;
 return E_HOLD_LET_GO_AT;
}

/**
 * wl_ptr_fifo_presses - How many button presses wait in the queue.
 *
 * Return: the count of waiting clicks (wheel steps are not presses).
 */
static int wl_ptr_fifo_presses(void)
{
 int i, n = 0;

 for (i = 0; i < g_ptr_fifo_count; i++)
  if (g_ptr_fifo[wl_ptr_fifo_slot(i)].code < 0)
   n++;
 return n;
}

/**
 * wl_ptr_fifo_end - Give the queue's block back, at the display's end.
 */
static void wl_ptr_fifo_end(void)
{
 free(g_ptr_fifo);
 g_ptr_fifo = NULL;
 g_ptr_fifo_capacity = 0;
 g_ptr_fifo_head = 0;
 g_ptr_fifo_count = 0;
}

/**
 * wl_keys_accepted - How many keys the key queue has taken in since the
 * display started (the refused ones are not in it).
 *
 * The mark a click or wheel step carries: the keys typed before it are those
 * many, so it is read once as many keys have left the queue.
 */
static long wl_keys_accepted(void)
{
 long added, taken, refused, dropped;

 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 return added - refused;
}

/**
 * wl_ptr_fifo_due - Is the oldest waiting click or wheel step the next input?
 *
 * What the user gets: keys and clicks are read in the order they were made.
 * A click is next once every key typed before it has been read (or dropped);
 * the keys typed after it wait behind it.  With no key waiting the oldest
 * click is next.
 * Return: non-zero when the oldest click or wheel step is to be read before
 * the waiting keys.
 */
static int wl_ptr_fifo_due(void)
{
 long added, taken, refused, dropped;

 if (g_ptr_fifo_count == 0)
  return 0;
 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 return taken + dropped >= g_ptr_fifo[wl_ptr_fifo_slot(0)].keys_ahead;
}
static unsigned long g_ptr_events; /* pointer events heard so far: a held
                                      button's wait compares it before and
                                      after to tell the pointer woke it   */
static unsigned long g_ptr_releases; /* button releases heard so far        */
static int g_ptr_release_after_key;  /* the last release found a key queued  */
static const char *g_wl_mousetest;/* XWPE_WL_MOUSETEST: report first mouse code */
static const char *g_wl_dump_path;/* XWPE_WL_DUMP: mirror each frame to this PPM */

WpeWlInfo WpeWl;

/* Default surface size while the font cell is not yet known (W2 sets the real
   cell metrics): 80x24 cells at a nominal 8x16 px cell. */
#define WPE_WL_DEF_COLS 80
#define WPE_WL_DEF_ROWS 24
#define WPE_WL_DEF_CW    8
#define WPE_WL_DEF_CH   16

static uint32_t wl_umin(uint32_t a, uint32_t b) { return a < b ? a : b; }

/* The newest seat version the pointer listener has handlers for: 8 adds the
   value120 amount of a wheel, 5 the source, discrete count and frame. */
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
#define WL_SEAT_BIND_MAX 8
#else
#define WL_SEAT_BIND_MAX 5
#endif

/* Forward declarations (used before their definitions further down). */
static void e_w_render_dirty_cells(int force);
static void wl_selftest_fill_grid(void);
static void wl_pump_once(int block);
static void wl_repeat_disarm(void);
static void wl_repeat_give_due(void);
static int wl_key_press(xkb_keycode_t code);

/** An xkb keycode is the evdev key plus this. */
#define WL_EVDEV_KEYCODE_OFFSET 8

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  The compositor connection: the only code that does libwayland I/O
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* Does the shared loop watch the compositor connection (keys, pointer)? */
static int g_wl_keyboard_watched = 0;

/* The descriptor the loop was last told to watch for the compositor: the
   reader's wake pipe, or the socket when no reader runs. */
static int g_wl_watched_fd = -1;

/* Set once the backend is published.  Before that a failed call keeps the
   old way out (the caller falls back to X11); after it a broken connection
   ends the editor through the lost-display owner. */
static int g_wl_conn_armed = 0;

/**
 * wl_drop_unapplied_input - Drop the input the editor never applied and give
 * the count of the typed keys to the line that says the display is gone.
 *
 * What the user gets: when the compositor goes away the editor saves what it
 * has applied at once, and the line on the terminal says how many typed keys
 * were not part of that, so no key vanishes unsaid.  The waiting keys and a
 * click or wheel step not yet taken are dropped, never applied: nothing from
 * a dead display is run through the editor.  A dropped click is not a typed
 * key and is not counted, so the clause counts keys only.  The count is read
 * here, before the teardown frees the queue and zeroes its counters.  (X11
 * has no such count: Xlib's queue cannot be counted safely once the
 * connection is lost.)
 */
static void wl_drop_unapplied_input(void)
{
 wl_ptr_fifo_clear();
 wpe_wl_im_reset("display lost");
 e_display_lost_unapplied(wpe_wlkeys_drop_all());
}

/**
 * wl_conn_read_deliver - Deliver, read the connection once, deliver again.
 *
 * What the user gets: every event the compositor has sent reaches the editor
 * (keys, pointer, resize), and a broken connection is reported.  The read
 * (we_wlsock.c) reads nothing while the default queue holds events: those
 * are delivered first and the read asked again.  The last delivery hands
 * over what the read brought, even when the read found the connection
 * broken, so the keys among those events are counted if the loss follows.
 * The one place that reads the connection, for the serving loop and for a
 * failed flush alike.  It first tells the reader thread that it delivers now
 * (before the delivery, so an event read meanwhile still wakes the next wait).
 * A held key's repeat that came due is given last,
 * after the read, so a release that was already sent ends the repeat first.
 * Return: -1 when the connection is broken, else 0.
 */
static int wl_conn_read_deliver(void)
{
 int broken = 0;
 int read_rc;
 long held = wpe_wlsock_take();

 if (held > 0)
  wpe_ui_trace("wl reader held %ld bytes", held);
 do
 {
  if (wl_display_dispatch_pending(WpeWl.display) < 0)
   broken = -1;
  read_rc = WPE_WLSOCK_READ_OK;
  if (!broken)
   read_rc = wpe_wlsock_read(WpeWl.display);
 } while (read_rc == WPE_WLSOCK_READ_DELIVER);
 if (read_rc == WPE_WLSOCK_READ_BROKEN)
  broken = -1;
 if (wl_display_dispatch_pending(WpeWl.display) < 0)
  broken = -1;
 if (broken == 0)
  wl_repeat_give_due();
 return broken;
}

/**
 * wl_conn_lost - The connection broke: end the editor without losing the
 * user's work.
 *
 * The compositor crashed, the session ended or a protocol error closed the
 * connection, so the window is gone.  The reason is read from libwayland
 * (the protocol error's interface and code, else the system's text) and given
 * to e_display_lost, which saves every window with unsaved changes to its
 * .ESV file and exits with code 1 at the editor's next wait.  From here on
 * no function of this section talks to the connection.  Returns, so it is
 * safe where the editor is in the middle of a repaint.
 */
static void wl_conn_lost(void)
{
 char why[128];
 const struct wl_interface *iface = NULL;
 uint32_t id = 0;
 int err;

 if (WpeWl.lost || !g_wl_conn_armed)
  return;
 WpeWl.lost = 1;
 wl_repeat_disarm();
 wl_drop_unapplied_input();
 err = wl_display_get_error(WpeWl.display);
 if (err == EPROTO)
 {
  uint32_t code = wl_display_get_protocol_error(WpeWl.display, &iface, &id);

  snprintf(why, sizeof why, "%s#%u: protocol error %u",
           iface ? iface->name : "unknown", id, code);
 }
 else
  snprintf(why, sizeof why, "%s", strerror(err ? err : errno));
 e_display_lost("the Wayland compositor", why);
}

/**
 * wpe_wl_conn_flush - Send what the editor has queued for the compositor.
 *
 * What the user gets: a frame or a request reaches the compositor at once.
 * A full socket is not an error (the next flush sends the rest); a broken
 * one ends the editor through wl_conn_lost, after every event the
 * compositor sent before the end is read and delivered (one read takes at
 * most 4096 bytes, so a single read would leave typed keys uncounted).  Does
 * nothing once the connection is lost.
 */
void wpe_wl_conn_flush(void)
{
 if (!WpeWl.display || WpeWl.lost)
  return;
 if (wl_display_flush(WpeWl.display) < 0 && errno != EAGAIN)
 {
  while (wl_conn_read_deliver() == 0)
   ;                              /* every key before the end is counted */
  wl_conn_lost();
 }
}

/**
 * wl_conn_flush - Flush the connection (see wpe_wl_conn_flush).
 */
static void wl_conn_flush(void)
{
 wpe_wl_conn_flush();
}

/**
 * wl_conn_roundtrip - Ask the compositor to answer everything sent so far.
 *
 * A broken connection ends the editor through wl_conn_lost.  Does nothing
 * once the connection is lost.
 */
static void wl_conn_roundtrip(void)
{
 if (!WpeWl.display || WpeWl.lost)
  return;
 if (wl_display_roundtrip(WpeWl.display) < 0)
  wl_conn_lost();
}

/**
 * wl_conn_dispatch - Serve the compositor: send, optionally wait, read, deliver.
 * @block: wait in the shared loop for something to happen first.
 *
 * What the user gets: keys, pointer events and the compositor's resize reach
 * the editor, and a compositor that went away is noticed here.  When @block
 * the wait is the editor's shared one, so a child's output, the end request
 * and the debugger are served meanwhile; after a loss it still waits there
 * (and nothing else), so the end request that e_display_lost made is served
 * and the editor never spins.  The connection is read once through the frame
 * owner (never through libwayland's own dispatch loop, which waits for an
 * event of the default queue), then the default queue is delivered.
 */
static void wl_conn_dispatch(int block)
{
 if (!WpeWl.display)
  return;
 wl_conn_flush();
 if (block)
  e_fd_key_wait(g_wl_keyboard_watched);
 if (WpeWl.lost)
  return;
 if (wl_conn_read_deliver() < 0)
  wl_conn_lost();
}

/* wpe_wl_dump_ppm - write the current buffer as a binary PPM (P6).  Diagnostic
   hook for headless tests; reads only local memory, issues no compositor call. */
int wpe_wl_dump_ppm(const char *path)
{
 FILE *f;
 int x, y;

 if (!WpeWl.pixels || WpeWl.width <= 0 || WpeWl.height <= 0)
  return -1;
 f = fopen(path, "wb");
 if (!f)
  return -1;

 fprintf(f, "P6\n%d %d\n255\n", WpeWl.width, WpeWl.height);
 for (y = 0; y < WpeWl.height; y++)
 {
  for (x = 0; x < WpeWl.width; x++)
  {
   uint32_t p = WpeWl.pixels[(size_t)y * WpeWl.width + x];
   unsigned char rgb[3];
   rgb[0] = (unsigned char)((p >> 16) & 0xff);  /* R */
   rgb[1] = (unsigned char)((p >> 8) & 0xff);   /* G */
   rgb[2] = (unsigned char)(p & 0xff);          /* B */
   fwrite(rgb, 1, 3, f);
  }
 }
 fclose(f);
 return 0;
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Protocol listeners
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

static void wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
 (void)data;
 xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void e_w_render_dirty_cells(int force);   /* full repaint after a realloc */

/* --- Interactive resize (compositor-driven) ---------------------------- *\
   During an interactive resize the compositor streams a configure event per
   pointer motion.  The configure listeners only RECORD the newest one (the
   frame owner, we_wlframe.c); the grid re-fit + repaint happen ONCE per pass
   of the key loop, in wl_apply_pending_resize, coalescing a whole burst into a
   single relayout.  This is the Wayland equivalent of what the X11
   ConfigureNotify handler does by draining the queue to the final size with
   XCheckTypedWindowEvent (we_xterm.c), and of the ncurses KEY_RESIZE drain
   (we_term.c).  The surface's configure events come through the frame
   owner's private queue, so a nested read of the connection (a pointer poll
   inside a repaint) can never deliver one in the middle of a relayout.
\* ----------------------------------------------------------------------- */

/**
 * e_w_repaint_resized - Wayland's repaint of the desk after a resize.
 *
 * Called only by the layout owner's walk.  Do NOT e_free_all_pics here: this
 * is a WpeIsXwin backend, so e_repaint_desk dereferences e_X_l_pic (the last
 * view's backing pic) and reallocates the views itself via
 * e_change_pic/e_u_screen_reset.  Freeing the pics first leaves e_X_l_pic
 * dangling, a use after free.  X11 likewise repaints without freeing pics;
 * only the terminal frees them, and it can because it is not WpeIsXwin
 * (e_repaint_desk skips the pic block).
 * e_repaint_desk reallocated the grid, so the altschirm shadow it diffs
 * against is fresh garbage; its dirty-cell refresh then leaves any cell whose
 * garbage happened to match unpainted (stale pixels on the newly exposed edge,
 * e.g. the right of the menu bar).  One full repaint paints every cell and
 * re-syncs the shadow.
 */
static void e_w_repaint_resized(void)
{
 if (WpeEditor == NULL)
  return;
 e_repaint_desk(WpeEditor->f[WpeEditor->mxedt]);
 e_w_render_dirty_cells(1);
 wpe_render_wayland_chrome();     /* the scrollbars over the cells */
 if (WpeRender.flush_all)
  WpeRender.flush_all();
}

/**
 * wl_apply_pending_resize - Take the newest configure at the top of the key loop.
 *
 * The frame owner fits the buffer to the compositor's configure and answers
 * it.  When the cell grid changed, the layout owner lays the windows and
 * every box out again here (see e_w_repaint_resized for the repaint), at the
 * top of the input loop, or from e_w_take_noted_resize for a loop that reads
 * no keys, and never from inside a paint or a callback.  The owner is not
 * re-entrant: the relayout's repaint can poll the pointer, but that pump
 * only queues the surface's events, so no second application starts under
 * the first.  (X11 handles ConfigureNotify at a single point of its event
 * loop for the same reason.)
 *
 * Return: 1 when the grid changed and the desk was laid out again: the key
 * reader then hands WPE_RESIZE to whoever reads keys, as X11's ConfigureNotify
 * and the terminal's KEY_RESIZE do, so a box that is up lays itself out again
 * over the new desk instead of vanishing until its next key.  0 otherwise.
 */
static int wl_apply_pending_resize(void)
{
 int old_scol, old_slns, cols, rows;

 e_screen_say_pending();
 if (!wpe_wlframe_apply(&cols, &rows))
  return 0;
 if (e_screen_take(cols, rows, &old_scol, &old_slns) == WPE_GRID_KEPT)
 {
  /* No memory for the larger grid: the editor keeps the one it has, and the
     frame is told, so the strip past it is black and the next configure is
     compared with the grid in use. */
  wpe_wlframe_keep_grid(MAXSCOL, MAXSLNS);
  /* Said at the pass that took the size and not at a later one, which waits
     for another event to reach the input loop: a configure from the
     compositor hands the editor no key of its own.  Said before the frame is
     shown, so the sentence rides in the commit that answers the configure
     and no frame is shown with the black strip and nothing said about it.
     The box's own paint presents the fitted frame, so the configure is
     answered here and not when the user answers the box. */
  e_screen_say_pending();
  wpe_wlframe_finish();
  return 0;
 }
 wpe_layout_screen_resized(old_scol, old_slns);
 wpe_wlframe_finish();
 return 1;
}

/**
 * wl_take_pending_walk - Lay the desk out for a walk the layout left pending.
 *
 * What the user gets: a screen a callback damaged under a box, or a resize
 * another path noted, is repaired at the top of the key reader, where the
 * terminal and X11 repair theirs.
 * Return: 1 when the walk ran: the reader hands WPE_RESIZE to its caller.
 */
static int wl_take_pending_walk(void)
{
 if (!wpe_layout_run_pending())
  return 0;
 wpe_wlframe_finish();
 return 1;
}

/**
 * wl_take_pending_size - Take a size the compositor sent, or a walk left
 * pending.
 * Return: 1 when the desk was laid out again.
 */
static int wl_take_pending_size(void)
{
 if (wl_apply_pending_resize())
  return 1;
 return wl_take_pending_walk();
}

/* xdg_surface.configure: a configure sequence is complete.  Record only: the
   frame owner answers it, with a buffer that fits, at the next top-level
   point.  A listener that acknowledged or committed here is how the editor
   once answered a new size with the old buffer. */
static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
 (void)data; (void)xs;
 wpe_wlframe_note_configure(serial);
}
static const struct xdg_surface_listener xdg_surface_listener = { xdg_surface_configure };

/* xdg_toplevel.configure: a size suggestion and the window's states.  Record
   only.  Headless and first-map often give 0x0, which means the editor
   chooses its own size. */
static void xdg_toplevel_configure(void *data, struct xdg_toplevel *tl,
                                   int32_t w, int32_t h, struct wl_array *states)
{
 (void)data; (void)tl;
 wpe_ui_trace("wl configure %dx%d", (int)w, (int)h);
 wpe_wlframe_note_toplevel(w, h, states);
}
static void xdg_toplevel_close(void *data, struct xdg_toplevel *tl)
{
 (void)data; (void)tl;
 WpeWl.running = 0;
}
/* configure_bounds (v4) and wm_capabilities (v3) are no-ops here; provided so
   the listener vtable is complete regardless of the bound xdg-shell version. */
static void xdg_toplevel_configure_bounds(void *data, struct xdg_toplevel *tl,
                                          int32_t w, int32_t h)
{ (void)data; (void)tl; (void)w; (void)h; }
static void xdg_toplevel_wm_capabilities(void *data, struct xdg_toplevel *tl,
                                         struct wl_array *caps)
{ (void)data; (void)tl; (void)caps; }
static const struct xdg_toplevel_listener xdg_toplevel_listener = {
 xdg_toplevel_configure,
 xdg_toplevel_close,
 xdg_toplevel_configure_bounds,
 xdg_toplevel_wm_capabilities
};

/* Registry: bind the globals xwpe needs.  Versions are capped to what this
   client actually uses so we never request more than we handle. */
static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *iface, uint32_t version)
{
 (void)data;
 if (!strcmp(iface, wl_compositor_interface.name))
 {
  WpeWl.compositor_version = wl_umin(version, 4);
  WpeWl.compositor = wl_registry_bind(reg, name, &wl_compositor_interface,
                                      WpeWl.compositor_version);
 }
 else if (!strcmp(iface, wl_shm_interface.name))
 {
  WpeWl.shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
 }
 else if (!strcmp(iface, xdg_wm_base_interface.name))
 {
  WpeWl.wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface,
                                   wl_umin(version, 1));
  xdg_wm_base_add_listener(WpeWl.wm_base, &wm_base_listener, NULL);
 }
 else if (!strcmp(iface, wl_seat_interface.name))
 {
  /* Bound now, driven in the keyboard/pointer phases. */
  WpeWl.seat = wl_registry_bind(reg, name, &wl_seat_interface,
                                wl_umin(version, WL_SEAT_BIND_MAX));
 }
 else if (!strcmp(iface, wl_data_device_manager_interface.name))
 {
  WpeWl.ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface,
                               wl_umin(version, 3));
 }
 else if (!strcmp(iface, zwp_primary_selection_device_manager_v1_interface.name))
 {
  WpeWl.psm = wl_registry_bind(reg, name,
                 &zwp_primary_selection_device_manager_v1_interface, 1);
 }
 else if (!strcmp(iface, zxdg_decoration_manager_v1_interface.name))
 {
  WpeWl.deco_manager = wl_registry_bind(reg, name,
                 &zxdg_decoration_manager_v1_interface, 1);
 }
}
static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name)
{ (void)data; (void)reg; (void)name; }
static const struct wl_registry_listener registry_listener = {
 registry_global, registry_global_remove
};

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Keyboard (wl_keyboard + xkbcommon)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* A key is decoded when the compositor delivers it, not when it is read: the
   xkb state moves with every modifier event and libwayland keeps no raw
   event to look at later, which X11 does not need (Xlib keeps the event).
   The code put in the key queue (we_wlkeys.c) says by its number whether it
   is a character or a key. */

/* The keysym and modifiers of the last key the compositor delivered, for the
   key-codes view. */
static xkb_keysym_t g_wl_noted_keysym = 0;
static int g_wl_noted_ctrl = 0, g_wl_noted_shift = 0, g_wl_noted_alt = 0;

/**
 * e_w_key_facts - What the last key press was, as text.
 * @facts: out; raw holds the keysym and the modifiers, protocol says that the
 *   compositor sends keys whole.
 *
 * The key-codes view reads this: a Wayland window has no bytes, so it names the
 * keysym the way a key-event tool does.
 */
static void e_w_key_facts(WpeKeyFacts *facts)
{
 char name[64];

 facts->raw[0] = '\0';
 if (g_wl_noted_keysym != 0 &&
     xkb_keysym_get_name(g_wl_noted_keysym, name, sizeof name) > 0)
  WPE_FMT_SHOWN(facts->raw, "keysym %s (0x%x), ctrl %d shift %d alt %d",
                name, (unsigned)g_wl_noted_keysym, g_wl_noted_ctrl, g_wl_noted_shift,
                g_wl_noted_alt);
 WPE_FMT_SHOWN(facts->protocol, "Wayland key events, no protocol to ask");
}

/**
 * wl_key_take - Take the key code @want out of the queue if it was typed.
 *
 * Every other key stays where it was, so what the user typed before an Esc
 * that stops a wait is still read by the editor afterwards.  A decoded
 * character is never taken for a key code of the same number.
 * Return: @want, or 0 when it is not queued.
 */
static int wl_key_take(int want);

/**
 * wl_fold_key - A queued key as the editor reads it.
 * @code: what the decoder queued.
 * Return: the code after the key table's fold (Ctrl+[ is Esc, Ctrl+H is
 * Backspace), in the key style in use.
 */
static int wl_fold_key(int code)
{
 int edopt = 0;

 if (WpeEditor)
  edopt = WpeEditor->edopt;
 return(wpe_binding_fold(code, wpe_binding_style(edopt), WPE_CTX_EDIT));
}

/**
 * wl_key_is_wanted - Whether a queued key is the one a loop asked for.
 * @code: the queued key.
 * @arg: points to the wanted key code (an int).
 *
 * The queue holds what the decoder gave (Ctrl+[ is a code of its own); the
 * key the user asked for is the one the editor reads after the fold.
 */
static int wl_key_is_wanted(int code, void *arg)
{
 int want = *(int *)arg;

 return wl_fold_key(code) == want;
}

static int wl_key_take(int want)
{
 if (wpe_wlkeys_take(wl_key_is_wanted, &want) == 0)
  return 0;
 return want;
}

/**
 * wl_mods - The modifiers held, as the key table reads them.
 * @ctrl, @shift, @alt: whether each is held (xkb's effective state).
 * Return: WPE_MOD_* bits.
 */
static unsigned wl_mods(int ctrl, int shift, int alt)
{
 unsigned mods = WPE_MOD_NONE;

 if (ctrl)
  mods |= WPE_MOD_CTRL;
 if (shift)
  mods |= WPE_MOD_SHIFT;
 if (alt)
  mods |= WPE_MOD_ALT;
 return mods;
}

/**
 * wl_table_key - The editor key for a keysym the key table binds.
 * @sym: the key's symbol; @mods: the modifiers held (WPE_MOD_*).
 *
 * Function keys, the cursor block, Shift+Tab, Break (and Ctrl+Pause) and the
 * Sun keys give the same code here as on the terminal and on X11.
 * Return: the key code, or 0 when the symbol is not a bound key (a letter,
 * a dead key, a modifier), so the caller goes on with the text it produced.
 */
static int wl_table_key(xkb_keysym_t sym, unsigned mods)
{
 WpeBaseKey base;

 if (!wpe_key_from_keysym((unsigned long)sym, &mods, &base))
  return 0;
 return wpe_key_code(base, mods);
}

/**
 * wl_chord_codepoint - The character of the physical key behind a chord.
 * @code: the xkb keycode.
 *
 * Reads the first layout of the keymap that has a Latin letter on the key, so
 * Ctrl-S is Save on a Cyrillic or Greek layout too, where the active layout
 * would give the layout's own letter.  A key with no Latin letter gives its
 * first layout's symbol when that is a digit, punctuation, Space or Tab.
 * Return: the codepoint for wpe_key_code_char(), or 0.
 */
/* "no symbol on this key": xkbcommon's NoSymbol, which is 0. */
#define WL_NO_KEYSYM 0

static int wl_chord_codepoint(xkb_keycode_t code)
{
 const xkb_keysym_t *syms;
 xkb_layout_index_t layout, layouts;
 xkb_keysym_t first = WL_NO_KEYSYM;

 if (!WpeWl.xkb_keymap)
  return 0;
 layouts = xkb_keymap_num_layouts_for_key(WpeWl.xkb_keymap, code);
 for (layout = 0; layout < layouts; layout++)
 {
  if (xkb_keymap_key_get_syms_by_level(WpeWl.xkb_keymap, code, layout, 0,
                                       &syms) < 1)
   continue;
  if (first == WL_NO_KEYSYM)
   first = syms[0];
  if (wpe_keysym_is_chord_letter((unsigned long)syms[0]))
   return wpe_keysym_chord_codepoint((unsigned long)syms[0]);
 }
 if (first == WL_NO_KEYSYM)
  return 0;
 return wpe_keysym_chord_codepoint((unsigned long)first);
}

/**
 * wl_chord_key - The key code of a Ctrl or Alt chord, from the physical key.
 * @chord_cp: the Latin letter of the physical key (wl_chord_codepoint), 0 for
 * none; @ctrl, @shift, @alt: the modifiers held.
 *
 * What the user gets: Ctrl-Shift-P and Alt-Shift-S are the same codes here as
 * on the terminal and on X11, whatever character the layout types, and Ctrl-S
 * is Save on a Cyrillic layout too.  The chord key owner decides the code.
 * Return: the chord's code, 0 when no Ctrl or Alt is held, the key has no
 * Latin letter, or the chord has no code.
 */
static int wl_chord_key(int chord_cp, int ctrl, int shift, int alt)
{
 if (!ctrl && !alt)
  return 0;
 if (chord_cp == 0)
  return 0;
 return wpe_key_code_char(chord_cp, wl_mods(ctrl, shift, alt));
}

/* keysym_to_xwpe - map an xkbcommon keysym (plus the UTF-8 text it produced and
   the active modifiers) to an internal xwpe key code.  This mirrors the X11
   translation in e_x_getch: both hand the keysym to the one key table
   (we_keymap.c), since xkbcommon's XKB_KEY_* values are the
   same numbers as Xlib's XK_*, so the two backends agree key-for-key.  `u8len`
   plays the role of XLookupString's charcount: 1 means a character was
   produced; 0 or >1 means a special key or a multibyte codepoint.  Returns 0
   when nothing maps (the caller drops it). */
int keysym_to_xwpe(xkb_keysym_t sym, const char *utf8, int u8len,
                   int ctrl, int shift, int alt, int chord_cp)
{
 unsigned mods = wl_mods(ctrl, shift, alt);
 int c;

 /* A chord with Ctrl or Alt is decided by the key's place on the keyboard. */
 c = wl_chord_key(chord_cp, ctrl, shift, alt);
 if (c != 0)
  return c;

 /* The keys the table binds (function keys, the cursor block, Shift+Tab,
    Break, the Sun keys) are decoded by the table every display shares. */
 c = wl_table_key(sym, mods);
 if (c != 0)
  return c;

 if (u8len == 1)
 {
  unsigned char ch = (unsigned char)utf8[0];

  if (ch == 127)
   return wpe_key_code(WPE_KEY_DELETE, mods);
  if (shift && ch == '\t')
   return wpe_key_code(WPE_KEY_TAB, WPE_MOD_SHIFT);
  if (alt)
   c = e_tast_sim(shift ? toupper(ch) : ch);   /* Alt+<letter> menu accelerator */
  else
   return ch;
 }

 if (c != 0)
  return c;
 if (u8len >= 2 && ((unsigned char)utf8[0] & 0xC0) == 0xC0)
 {
  int cp = e_utf8_to_codepoint((unsigned char *)utf8, u8len);
  if (cp > 0)
   return wpe_text_code(cp);
 }
 return 0;
}

static void wl_active_mods(int *ctrl, int *shift, int *alt)
{
 *ctrl  = WpeWl.xkb_state && xkb_state_mod_name_is_active(
            WpeWl.xkb_state, XKB_MOD_NAME_CTRL,  XKB_STATE_MODS_EFFECTIVE) > 0;
 *shift = WpeWl.xkb_state && xkb_state_mod_name_is_active(
            WpeWl.xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
 *alt   = WpeWl.xkb_state && xkb_state_mod_name_is_active(
            WpeWl.xkb_state, XKB_MOD_NAME_ALT,   XKB_STATE_MODS_EFFECTIVE) > 0;
}

/* Key auto-repeat.  Wayland sends ONE press and ONE release per key and leaves
   repeating a held key to the client, using the compositor's repeat_info
   (rate = keys/second, delay = ms before the first repeat).  We drive it with a
   timerfd in the shared fd-loop: on the press of a repeatable key we arm the
   timer (delay, then 1000/rate interval); each expiry re-injects the key; the
   key's own release (or another key pressed, or losing focus) disarms it. */
static int g_repeat_fd    = -1;
static uint32_t g_repeat_key = 0;   /* the evdev key repeating, whose release ends it */
static int g_repeat_rate  = 25;     /* keys/second (0 = repeat disabled)         */
static int g_repeat_delay = 600;    /* ms before the first repeat                */
static int g_repeat_due   = 0;      /* the timer expired since the last read     */
/* The key the user holds down: its evdev key (0 once let go or the focus is
   lost), the editor's code it gave, and the number of the press that began
   the hold; the repeats the editor makes are not new presses. */
static uint32_t g_wl_hold_code = 0;
static int g_wl_hold_key = 0;
static unsigned long g_wl_hold_id = 0;

static void wl_repeat_disarm(void)
{
 struct itimerspec its;
 g_repeat_key = 0;                  /* no key is held: nothing to give */
 g_repeat_due = 0;
 if (g_repeat_fd < 0)
  return;
 memset(&its, 0, sizeof its);       /* all-zero = disarm the timer */
 timerfd_settime(g_repeat_fd, 0, &its, NULL);
}

/**
 * wl_repeat_arm - A repeatable key was pressed: it repeats while it is held.
 * @key: its evdev key, whose release (and no other key's) ends the repeat.
 *
 * What the user gets: the held key is pressed again at each repeat, through
 * the same decoder as the first press, so a held letter after an accent is
 * the plain letter and a held dead key makes a spacing accent every second
 * press, as the X server's repeated presses do.
 */
static void wl_repeat_arm(uint32_t key)
{
 struct itimerspec its;
 if (g_repeat_fd < 0 || g_repeat_rate <= 0)
  return;
 g_repeat_key = key;
 g_repeat_due = 0;
 its.it_value.tv_sec     = g_repeat_delay / 1000;
 its.it_value.tv_nsec    = (long)(g_repeat_delay % 1000) * 1000000L;
 its.it_interval.tv_sec  = 0;
 its.it_interval.tv_nsec = 1000000000L / g_repeat_rate;
 timerfd_settime(g_repeat_fd, 0, &its, NULL);
}

/**
 * wl_repeat_key_released - A key was let go: the repeat ends if it was the
 * repeating key's.
 * @key: the evdev key let go.
 *
 * What the user gets: a key held on repeats until its own release, also when
 * a key pressed before it is let go meanwhile (fast typing rolls from one
 * key to the next), as the X server repeats the last key pressed.
 */
static void wl_repeat_key_released(uint32_t key)
{
 if (key == g_repeat_key)
  wl_repeat_disarm();
 if (key == g_wl_hold_code)
  g_wl_hold_code = 0;
}

/**
 * e_w_key_hold - Is this key the one the user holds down now?
 * @key: the editor's code of a key.
 * Return: 0 when it is not held (let go, another key, focus lost), else the
 * number of the press that began the hold: the repeats the editor makes of a
 * held key carry the same number, a new press a new one.
 */
static unsigned long e_w_key_hold(int key)
{
 unsigned long stamped = wpe_wlkeys_last_hold(key);

 if (stamped != 0)
  return stamped;               /* the hold the key came with, whatever was let go since */
 return (g_wl_hold_code != 0 && key == g_wl_hold_key) ? g_wl_hold_id : 0;
}

/**
 * wl_repeat_fire - The repeat timer expired: note it, give nothing yet.
 * @fd: the timer; @data: unused.
 *
 * The release of the key may already wait in the compositor's socket: an
 * editor that was busy reads the expiry and the release in the same wake,
 * and the shared loop serves the timer before the connection is read.  So
 * the expiry is only noted here, and the key is given by wl_repeat_give_due
 * once the connection has been read: what the user gets is a key that
 * stops at its release, however late the editor reads it.
 */
static void wl_repeat_fire(int fd, void *data)
{
 uint64_t expirations;
 (void)data;
 if (read(fd, &expirations, sizeof expirations) != (ssize_t)sizeof expirations)
  return;
 g_repeat_due = 1;
}

/**
 * wl_repeat_give_due - Give the held key's repeat that came due, after the
 * connection was read.
 *
 * Called by wl_conn_read_deliver, the one reader of the connection, after
 * its last delivery: a release that was in the socket has disarmed the
 * repeat by then, so a key let go never repeats once more.  One key per
 * read, whatever the expiry count says: after a stall the timer's backlog
 * given all at once would run the cursor on.  The repeat is a press of the
 * held key, decoded as any press is (wl_key_press).
 */
static void wl_repeat_give_due(void)
{
 int given;

 if (!g_repeat_due || g_repeat_key == 0)
  return;
 g_repeat_due = 0;
 given = wl_key_press(g_repeat_key + WL_EVDEV_KEYCODE_OFFSET);
 wpe_ui_trace("wl key repeat give code=%d", given);
}

/* How many keymaps the compositor has sent this run, for the trace. */
static int g_wl_keymaps_seen;

/**
 * wl_keymap_trace - Say in $XWPE_UI_TRACE that a keymap arrived.
 *
 * Writes "wl keymap <n>", n counting the keymaps of this run, so a test that
 * changed the compositor's layout waits for the count to rise before it types
 * instead of sleeping.
 */
static void wl_keymap_trace(void)
{
 g_wl_keymaps_seen++;
 wpe_ui_trace("wl keymap %d", g_wl_keymaps_seen);
}

static void kbd_keymap(void *data, struct wl_keyboard *kbd, uint32_t format,
                       int fd, uint32_t size)
{
 char *map;

 (void)data; (void)kbd;
 if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
 map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
 if (map == MAP_FAILED) { close(fd); return; }

 wpe_wl_im_reset("keymap");      /* a new layout ends a half typed sequence */
 if (WpeWl.xkb_state)  { xkb_state_unref(WpeWl.xkb_state);   WpeWl.xkb_state = NULL; }
 if (WpeWl.xkb_keymap) { xkb_keymap_unref(WpeWl.xkb_keymap); WpeWl.xkb_keymap = NULL; }
 WpeWl.xkb_keymap = xkb_keymap_new_from_string(WpeWl.xkb_ctx, map,
   XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
 munmap(map, size);
 close(fd);
 if (WpeWl.xkb_keymap)
  WpeWl.xkb_state = xkb_state_new(WpeWl.xkb_keymap);
 wl_keymap_trace();
}

static void kbd_enter(void *data, struct wl_keyboard *kbd, uint32_t serial,
                      struct wl_surface *surface, struct wl_array *keys)
{
 (void)data; (void)kbd; (void)serial; (void)surface; (void)keys;
 WpeWl.kbd_focus = 1;
 wpe_paint_keyboard_came();   /* a question that opened while he was elsewhere has its second from now */
 wpe_ui_trace("wl keyboard here");      /* the keys go to the editor's window from here on */
}

static void kbd_leave(void *data, struct wl_keyboard *kbd, uint32_t serial,
                      struct wl_surface *surface)
{
 (void)data; (void)kbd; (void)serial; (void)surface;
 WpeWl.kbd_focus = 0;
 wpe_ui_trace("wl keyboard away");      /* another client has it, wl-copy for a moment */
 g_wl_hold_code = 0;          /* focus lost: no key is held here any more */
 wl_repeat_disarm();
 wpe_wl_im_focus_out();       /* and no accent is half typed here any more */
}

/** The most bytes of text one key press gives, the input method owner's. */
#define WL_KEY_TEXT_MAX WPE_WL_IM_TEXT_MAX

/**
 * wl_note_key - Remember the last key press for the key-codes view.
 * @sym: its key symbol; @ctrl, @shift, @alt: the modifiers held.
 */
static void wl_note_key(xkb_keysym_t sym, int ctrl, int shift, int alt)
{
 g_wl_noted_keysym = sym;
 g_wl_noted_ctrl = ctrl;
 g_wl_noted_shift = shift;
 g_wl_noted_alt = alt;
}

/**
 * wl_text_is_several - Does the text hold more than one character?
 * @text: UTF-8 bytes; @length: how many.
 */
static int wl_text_is_several(const char *text, int length)
{
 if (length < 2)
  return 0;
 return e_utf8_seq_len((const unsigned char *)text, length) < length;
}

/**
 * wl_queue_text - Queue the characters of a text, one key each.
 * @text: UTF-8 bytes; @length: how many.
 *
 * What the user gets: a Compose line that gives two characters types both,
 * each as a key of its own, as the characters of a paste are.  The one place
 * besides wl_key_press that queues a key.
 */
static void wl_queue_text(const char *text, int length)
{
 int at = 0;
 int size;

 while (at < length)
 {
  size = e_utf8_seq_len((const unsigned char *)text + at, length - at);
  wpe_wlkeys_add(keysym_to_xwpe(WL_NO_KEYSYM, text + at, size, 0, 0, 0, 0));
  at += size;
 }
}

/**
 * wl_key_press - Decode one key press and queue what it types.
 * @code: the xkb keycode of the key.
 *
 * What the user gets: a dead key and a Compose sequence give their character
 * (the input method owner decides), a Ctrl or Alt chord acts and ends a half
 * typed sequence, and a key the sequence keeps or cancels types nothing.  The
 * one decoder of a press: the compositor's key event calls it.
 * Return: the code the key gave, 0 when it gave none or several characters.
 */
static int wl_key_press(xkb_keycode_t code)
{
 char text[WL_KEY_TEXT_MAX];
 xkb_keysym_t sym;
 int length, ctrl, shift, alt, xwc;

 if (!WpeWl.xkb_state)
  return 0;
 length = wpe_wl_im_lookup(WpeWl.xkb_state, code, text, sizeof text, &sym);
 wl_active_mods(&ctrl, &shift, &alt);
 wl_note_key(sym, ctrl, shift, alt);
 xwc = wl_chord_key(wl_chord_codepoint(code), ctrl, shift, alt);
 if (xwc != 0)
  wpe_wl_im_reset("chord");
 else if (wl_text_is_several(text, length))
 {
  wl_queue_text(text, length);
  return 0;
 }
 else
  xwc = keysym_to_xwpe(sym, text, length, ctrl, shift, alt, 0);
 WPE_TRACE("wayland", "kbd_key sym=0x%x u8len=%d ctrl=%d shift=%d alt=%d -> %d\n",
           (unsigned)sym, length, ctrl, shift, alt, xwc);
 wpe_wlkeys_next_hold(g_wl_hold_id);
 wpe_wlkeys_add(xwc);
 return xwc;
}

static void kbd_key(void *data, struct wl_keyboard *kbd, uint32_t serial,
                    uint32_t time, uint32_t key, uint32_t state)
{
 xkb_keycode_t code = key + WL_EVDEV_KEYCODE_OFFSET;

 (void)data; (void)kbd; (void)time;
 WpeWl.last_serial = serial;     /* freshest serial for set_selection */
 if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
 {
  wl_repeat_key_released(key);
  return;
 }
 if (!WpeWl.xkb_state)
  return;
 g_wl_hold_id++;                 /* before the key is queued: it carries this hold */
 g_wl_hold_key = wl_key_press(code);
 g_wl_hold_code = key;
 /* Hold-to-repeat: arm for keys xkb marks repeatable (arrows, letters, dead
    keys), whatever the press decoded to, never for modifiers/locks.  A new
    repeatable key replaces the previous. */
 if (WpeWl.xkb_keymap && xkb_keymap_key_repeats(WpeWl.xkb_keymap, code))
  wl_repeat_arm(key);
 else
  wl_repeat_disarm();
}

static void kbd_modifiers(void *data, struct wl_keyboard *kbd, uint32_t serial,
                          uint32_t dep, uint32_t lat, uint32_t lck, uint32_t group)
{
 (void)data; (void)kbd; (void)serial;
 if (WpeWl.xkb_state)
  xkb_state_update_mask(WpeWl.xkb_state, dep, lat, lck, 0, 0, group);
}

static void kbd_repeat_info(void *data, struct wl_keyboard *kbd, int32_t rate, int32_t delay)
{
 (void)data; (void)kbd;
 g_repeat_rate  = rate;    /* keys/second; 0 = the compositor asks for no repeat */
 g_repeat_delay = delay;   /* ms before the first repeat */
}

static const struct wl_keyboard_listener kbd_listener = {
 kbd_keymap, kbd_enter, kbd_leave, kbd_key, kbd_modifiers, kbd_repeat_info
};

/* Translate a Wayland button code (BTN_*) to xwpe's button bit. */
static int wl_btn_bit(uint32_t button)
{
 if (button == BTN_LEFT)   return 1;
 if (button == BTN_MIDDLE) return 2;
 if (button == BTN_RIGHT)  return 4;
 return 0;
}

/* Pointer cursor.  A client must set its own cursor whenever the pointer enters
   its surface; if it does not, the compositor keeps whatever it last showed --
   so the resize cursor from the decoration border leaks into the edit area.
   xwpe uses a plain arrow over the whole window, matching the X11 backend
   (WpeEditingShape = XC_top_left_arrow). */
static struct wl_cursor_theme *g_cursor_theme;
static struct wl_cursor       *g_cursor;
static struct wl_surface      *g_cursor_surface;

static void wl_cursor_init(void)
{
 const char *env;
 int size = 24;

 if (g_cursor_theme || !WpeWl.shm)
  return;
 env = getenv("XCURSOR_SIZE");
 if (env && atoi(env) > 0)
  size = atoi(env);
 g_cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size, WpeWl.shm);
 if (!g_cursor_theme)
  return;
 g_cursor = wl_cursor_theme_get_cursor(g_cursor_theme, "left_ptr");
 if (!g_cursor)
  g_cursor = wl_cursor_theme_get_cursor(g_cursor_theme, "default");
 if (WpeWl.compositor)
  g_cursor_surface = wl_compositor_create_surface(WpeWl.compositor);
}

/* Point the seat at our arrow cursor for this enter serial. */
static void wl_cursor_apply(uint32_t serial)
{
 struct wl_cursor_image *img;
 struct wl_buffer *buf;

 if (!WpeWl.pointer || !g_cursor || !g_cursor_surface)
  return;
 img = g_cursor->images[0];
 buf = wl_cursor_image_get_buffer(img);
 if (!buf)
  return;
 wl_pointer_set_cursor(WpeWl.pointer, serial, g_cursor_surface,
                       img->hotspot_x, img->hotspot_y);
 wl_surface_attach(g_cursor_surface, buf, 0, 0);
 wl_surface_damage(g_cursor_surface, 0, 0, img->width, img->height);
 wl_surface_commit(g_cursor_surface);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy)
{
 (void)data; (void)p; (void)surface;
 g_ptr_px = wl_fixed_to_int(sx);
 g_ptr_py = wl_fixed_to_int(sy);
 wl_cursor_apply(serial);
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface)
{ (void)data; (void)p; (void)serial; (void)surface; }

static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time,
                       wl_fixed_t sx, wl_fixed_t sy)
{
 (void)data; (void)p; (void)time;
 g_ptr_events++;
 g_ptr_px = wl_fixed_to_int(sx);
 g_ptr_py = wl_fixed_to_int(sy);
}

/**
 * wl_note_release_order - Note whether a key was already typed when a button
 * came up.
 *
 * What the user gets: a release followed by a key in one wake runs the row
 * the release was on, and a key followed by a release chooses nothing, in
 * the order the user did them (the hold's wait reads this after one
 * dispatch, where both have arrived).  Wayland has no queue the two share,
 * so the order is noted when the release is heard.
 */
static void wl_note_release_order(void)
{
 g_ptr_release_after_key = (wpe_wlkeys_waiting() > 0);
 g_ptr_releases++;
}

/**
 * wl_ptr_enqueue_here - Keep a click or wheel step made where the pointer is.
 * @code: -bit for a press, WPE_SCROLL_UP or WPE_SCROLL_DOWN for a wheel step.
 * @time: the server's time of the press; 0 for a wheel step, which has no
 *        double click.
 *
 * What the user gets: the gesture is acted on at the cell it was made in, with
 * the modifiers held then, after those made before it.
 */
static void wl_ptr_enqueue_here(int code, uint32_t time)
{
 WlPtrEvent ev;
 int ctrl, shift, alt;

 ev.code = code;
 ev.time = time;
 ev.x = WpeRender.font_width > 0 ? wpe_pixel_to_cell(g_ptr_px, WpeRender.font_width) : e_mouse.x;
 ev.y = WpeRender.font_height > 0 ? wpe_pixel_to_cell(g_ptr_py, WpeRender.font_height) : e_mouse.y;
 if (code < 0)
  wpe_ui_trace("wayland pointer %d,%d is cell %d,%d of %dx%d", g_ptr_px, g_ptr_py, ev.x, ev.y, MAXSCOL, MAXSLNS);
 wl_active_mods(&ctrl, &shift, &alt);
 ev.k = (shift ? E_MOUSE_MOD_SHIFT : 0) | (ctrl ? E_MOUSE_MOD_CTRL : 0) |
        (alt ? E_MOUSE_MOD_ALT : 0);
 ev.keys_ahead = wl_keys_accepted();
 ev.let_go = 0;
 ev.let_go_px = ev.let_go_py = 0;
 ev.after_let_go = g_ptr_taken.let_go;
 wl_ptr_fifo_push(&ev);
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial,
                       uint32_t time, uint32_t button, uint32_t state)
{
 int bit = wl_btn_bit(button);

 (void)data; (void)p;
 WpeWl.last_serial = serial;     /* freshest serial for set_selection */
 g_ptr_events++;
 WPE_TRACE("wayland", "ptr_button button=%u state=%u bit=%d px=%d py=%d\n",
           button, state, bit, g_ptr_px, g_ptr_py);
 if (!bit)
  return;
 if (state == WL_POINTER_BUTTON_STATE_PRESSED)
 {
  g_ptr_btn |= bit;
  if (time != 0)
   g_ptr_press_heard = time;
  /* A press the editor can act on in e_w_getch (the X11 ButtonPress path):
     it is queued with its cell and modifiers, and e_mouse is set only when
     the reader takes it. */
  wl_ptr_enqueue_here(-bit, time);
 }
 else
 {
  g_ptr_btn &= ~bit;
  wl_ptr_note_let_go(bit, g_ptr_px, g_ptr_py);
  wl_note_release_order();
 }
}

/* Vertical wheel -> the editor's scroll keys, one step per wheel notch as
   X11 sends one button press per notch.  The events of one scroll are
   gathered by the axis owner (we_wlaxis.c) and the steps are decided at the
   frame, as the protocol says; a seat too old to send frames (below version
   5) is acted on at each value event, one step each. */
#define WL_SEAT_FRAME_VERSION 5   /* the seat version that sends frames */
static WlAxis g_axis;             /* the scroll group being gathered */

/**
 * wl_axis_enqueue_steps - Queue @steps wheel steps, down when positive.
 *
 * What the user gets: the view scrolls by the notches the scroll was worth,
 * the same number of steps whichever the mouse or pad sent.
 */
static void wl_axis_enqueue_steps(int steps)
{
 int code = steps > 0 ? WPE_SCROLL_DOWN : WPE_SCROLL_UP;

 if (steps < 0)
  steps = -steps;
 for (; steps > 0; steps--)
  wl_ptr_enqueue_here(code, 0);
}

/**
 * wl_seat_sends_frames - Does this seat close its scroll groups with a frame?
 * Return: non-zero for seat version 5 and later.
 */
static int wl_seat_sends_frames(void)
{
 return WpeWl.seat &&
        wl_seat_get_version(WpeWl.seat) >= WL_SEAT_FRAME_VERSION;
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time,
                     uint32_t axis, wl_fixed_t value)
{
 (void)data; (void)p; (void)time;
 g_ptr_events++;
 if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
  return;
 if (!wl_seat_sends_frames())
 {
  wl_axis_enqueue_steps(wpe_wlaxis_event_step(wl_fixed_to_double(value)));
  return;
 }
 wpe_wlaxis_value(&g_axis, wl_fixed_to_double(value));
}

/* The end of one scroll group: its steps are decided now. */
static void ptr_frame(void *d, struct wl_pointer *p)
{
 (void)d; (void)p;
 wl_axis_enqueue_steps(wpe_wlaxis_frame(&g_axis));
}

static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s)
{
 (void)d; (void)p;
 wpe_wlaxis_source(&g_axis, (int)s);
}

/* The fingers left the pad: the travel that was not a step is forgotten. */
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a)
{
 (void)d; (void)p; (void)t;
 if (a == WL_POINTER_AXIS_VERTICAL_SCROLL)
  wpe_wlaxis_stop(&g_axis);
}

/* A wheel's discrete count of the group (seat version 5). */
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v)
{
 (void)d; (void)p;
 if (a == WL_POINTER_AXIS_VERTICAL_SCROLL)
  wpe_wlaxis_discrete(&g_axis, (int)v);
}

#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
/* A wheel's value120 amount of the group (seat version 8). */
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v)
{
 (void)d; (void)p;
 if (a == WL_POINTER_AXIS_VERTICAL_SCROLL)
  wpe_wlaxis_value120(&g_axis, (int)v);
}
#endif

static const struct wl_pointer_listener ptr_listener = {
 ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis,
 ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
 , ptr_axis_value120
#endif
};

/**
 * wl_repeat_open - Make the timer that repeats a held key.
 *
 * When the editor's loop cannot watch it (every stream slot taken), the
 * bottom row says so and the timer is closed: a held key then types once,
 * as with repeat turned off, instead of arming a timer nobody reads.
 */
static void wl_repeat_open(void)
{
 g_repeat_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
 if (g_repeat_fd < 0)
  return;
 if (e_fd_watch(g_repeat_fd, POLLIN, wl_repeat_fire, NULL, "key repeat") == 0)
 {
  wpe_ui_trace("wl key repeat timer fd=%d", g_repeat_fd);
  return;
 }
 close(g_repeat_fd);
 g_repeat_fd = -1;
}

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps)
{
 (void)data;
 if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !WpeWl.keyboard)
 {
  WpeWl.keyboard = wl_seat_get_keyboard(seat);
  wl_keyboard_add_listener(WpeWl.keyboard, &kbd_listener, NULL);
  if (g_repeat_fd < 0)   /* one key-repeat timer, driven by the shared fd-loop */
   wl_repeat_open();
 }
 else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && WpeWl.keyboard)
 {
  wl_keyboard_release(WpeWl.keyboard);
  WpeWl.keyboard = NULL;
 }
 if ((caps & WL_SEAT_CAPABILITY_POINTER) && !WpeWl.pointer)
 {
  WpeWl.pointer = wl_seat_get_pointer(seat);
  wpe_wlaxis_init(&g_axis);       /* a pointer starts with no scroll gathered */
  wl_pointer_add_listener(WpeWl.pointer, &ptr_listener, NULL);
  wl_cursor_init();               /* so ptr_enter can set our own arrow cursor */
 }
 else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && WpeWl.pointer)
 {
  wl_pointer_release(WpeWl.pointer);
  WpeWl.pointer = NULL;
 }
}
static void seat_name(void *data, struct wl_seat *seat, const char *name)
{ (void)data; (void)seat; (void)name; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Clipboard (wl_data_device: the system selection)

  Mirrors the X11 e_clip_x_set/get contract: a Copy makes xwpe own the selection
  and caches the text; e_clip_os_get returns NULL while WE own it (the editor's
  internal clipboard is then authoritative) and the external text only when
  another client owns the selection.
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

static const char *const WL_CLIP_MIME = "text/plain;charset=utf-8";

static char *g_clip_text;            /* our copied text (we own the selection) */
static size_t g_clip_len;
static int    g_clip_we_own;         /* xwpe currently owns the OS selection    */
static struct wl_data_source *g_clip_source;
static struct wl_data_offer  *g_clip_offer;   /* current selection offer (any owner) */

/* What a stalled paste reader is called on the status row. */
#define CLIP_READER_WHAT "the application pasting from the editor"

/* How long a pasting application may take no byte of the copied text before
   the editor gives its pipe up: a stranger that stopped must not keep a
   descriptor and a queue for the whole session. */
#define CLIP_READER_IDLE_MS 15000L

/**
 * clip_fd_nonblocking - Make a clipboard pipe's reads and writes return at
 * once.
 * @fd: one end of the pipe the compositor or we made for a transfer.
 *
 * What the user gets: a slow application on the other end never holds the
 * editor in a read or a write; the loop moves the bytes as the pipe allows.
 */
static void clip_fd_nonblocking(int fd)
{
 fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

/* Hand our cached copied text to a pasting client's fd and close it.  Shared by
   the CLIPBOARD (wl_data_source) and PRIMARY (zwp_primary_selection_source)
   send handlers -- both serve the same bytes.  The bytes go through the
   loop's writer: a pasting application that reads slowly (or stops) never
   freezes the editor, the loop writes the rest as the pipe takes it and closes
   it at the end. */
static void clip_send_bytes(int fd)
{
 int how;

 if (!g_clip_text || g_clip_len == 0)
 {
  close(fd);
  return;
 }
 clip_fd_nonblocking(fd);
 how = wpe_fd_write(fd, g_clip_text, g_clip_len, CLIP_READER_WHAT, NULL);
 if (how == WPE_FD_WRITE_SENT || how == WPE_FD_WRITE_QUEUED)
  wpe_fd_close_when_written_within(fd, CLIP_READER_IDLE_MS);   /* the loop writes the rest and closes */
 else
  wpe_fd_close(fd);
}
/* The compositor asks us to hand our copied text to a pasting client. */
static void clip_source_send(void *data, struct wl_data_source *src,
                             const char *mime, int fd)
{
 (void)data; (void)src; (void)mime;
 clip_send_bytes(fd);
}
/* A source was cancelled (another client took the selection, or we replaced it
   on the next Copy).  Destroy whatever source was cancelled so it never leaks;
   only drop ownership when the CURRENT source is the one being cancelled, so a
   stale source's late cancellation cannot clear the ownership we just took. */
static void clip_source_cancelled(void *data, struct wl_data_source *src)
{
 (void)data;
 if (src == g_clip_source)
 {
  g_clip_we_own = 0;
  g_clip_source = NULL;
 }
 wl_data_source_destroy(src);
}
static void clip_source_target(void *d, struct wl_data_source *s, const char *m)
{ (void)d; (void)s; (void)m; }
static void clip_source_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void clip_source_dnd_finished(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void clip_source_action(void *d, struct wl_data_source *s, uint32_t a)
{ (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener clip_source_listener = {
 clip_source_target, clip_source_send, clip_source_cancelled,
 clip_source_dnd_drop, clip_source_dnd_finished, clip_source_action
};

static void clip_offer_offer(void *d, struct wl_data_offer *o, const char *mime)
{ (void)d; (void)o; (void)mime; }
static void clip_offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a)
{ (void)d; (void)o; (void)a; }
static void clip_offer_action(void *d, struct wl_data_offer *o, uint32_t a)
{ (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener clip_offer_listener = {
 clip_offer_offer, clip_offer_source_actions, clip_offer_action
};

/* A new offer is being introduced; attach our listener before its mime events. */
static void ddev_data_offer(void *data, struct wl_data_device *dd,
                            struct wl_data_offer *offer)
{
 (void)data; (void)dd;
 wl_data_offer_add_listener(offer, &clip_offer_listener, NULL);
}
/* The selection changed: remember the current offer (ours or external). */
static void ddev_selection(void *data, struct wl_data_device *dd,
                           struct wl_data_offer *offer)
{
 (void)data; (void)dd;
 if (g_clip_offer && g_clip_offer != offer)
  wl_data_offer_destroy(g_clip_offer);
 g_clip_offer = offer;
}
static void ddev_enter(void *d, struct wl_data_device *dd, uint32_t s,
                       struct wl_surface *su, wl_fixed_t x, wl_fixed_t y,
                       struct wl_data_offer *o)
{ (void)d; (void)dd; (void)s; (void)su; (void)x; (void)y; (void)o; }
static void ddev_leave(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static void ddev_motion(void *d, struct wl_data_device *dd, uint32_t t,
                        wl_fixed_t x, wl_fixed_t y)
{ (void)d; (void)dd; (void)t; (void)x; (void)y; }
static void ddev_drop(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static const struct wl_data_device_listener ddev_listener = {
 ddev_data_offer, ddev_enter, ddev_leave, ddev_motion, ddev_drop, ddev_selection
};

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Primary selection (zwp_primary_selection_v1: the middle-click selection)

  The X11 backend owns BOTH the PRIMARY (middle-click paste) and CLIPBOARD
  selections on a Copy (we_xterm.c).  We match that here: alongside the
  wl_data_device CLIPBOARD source, a Copy also publishes a primary-selection
  source serving the same bytes, so a middle-click in a Wayland-native terminal
  or editor pastes the last Copy.  The text is shared (g_clip_text); only the
  protocol objects differ.
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

static struct zwp_primary_selection_source_v1 *g_pclip_source;
static struct zwp_primary_selection_offer_v1  *g_pclip_offer;
static int    g_pclip_we_own;        /* xwpe currently owns the PRIMARY selection */

static void pclip_source_send(void *data,
        struct zwp_primary_selection_source_v1 *src, const char *mime, int fd)
{ (void)data; (void)src; (void)mime; clip_send_bytes(fd); }

static void pclip_source_cancelled(void *data,
        struct zwp_primary_selection_source_v1 *src)
{
 (void)data;
 if (src == g_pclip_source)
 {
  g_pclip_we_own = 0;
  g_pclip_source = NULL;
 }
 zwp_primary_selection_source_v1_destroy(src);
}
static const struct zwp_primary_selection_source_v1_listener pclip_source_listener = {
 pclip_source_send, pclip_source_cancelled
};

static void pclip_offer_offer(void *d,
        struct zwp_primary_selection_offer_v1 *o, const char *mime)
{ (void)d; (void)o; (void)mime; }
static const struct zwp_primary_selection_offer_v1_listener pclip_offer_listener = {
 pclip_offer_offer
};

/* A new primary offer is being introduced; attach our listener before its mime
   events, exactly as ddev_data_offer does for the clipboard. */
static void pdev_data_offer(void *data,
        struct zwp_primary_selection_device_v1 *dev,
        struct zwp_primary_selection_offer_v1 *offer)
{
 (void)data; (void)dev;
 zwp_primary_selection_offer_v1_add_listener(offer, &pclip_offer_listener, NULL);
}
/* The primary selection changed: remember the current offer (ours or external). */
static void pdev_selection(void *data,
        struct zwp_primary_selection_device_v1 *dev,
        struct zwp_primary_selection_offer_v1 *offer)
{
 (void)data; (void)dev;
 if (g_pclip_offer && g_pclip_offer != offer)
  zwp_primary_selection_offer_v1_destroy(g_pclip_offer);
 g_pclip_offer = offer;
}
static const struct zwp_primary_selection_device_v1_listener pdev_listener = {
 pdev_data_offer, pdev_selection
};

/* e_clip_w_set - Copy: own the OS selection and cache the text (e_clip_os_set). */
static int e_clip_w_set(const char *utf8, int len)
{
 if (!WpeWl.ddm || !WpeWl.ddev)
  return(E_CLIP_REFUSED);        /* the compositor gave no data device: no selection to own */
 free(g_clip_text);
 g_clip_text = malloc((size_t)len + 1);
 if (!g_clip_text)
 {
  g_clip_len = 0;
  return(E_CLIP_REFUSED);
 }
 memcpy(g_clip_text, utf8, len);
 g_clip_text[len] = 0;
 g_clip_len = (size_t)len;

 g_clip_source = wl_data_device_manager_create_data_source(WpeWl.ddm);
 wl_data_source_add_listener(g_clip_source, &clip_source_listener, NULL);
 wl_data_source_offer(g_clip_source, WL_CLIP_MIME);
 wl_data_source_offer(g_clip_source, "text/plain");
 wl_data_source_offer(g_clip_source, "UTF8_STRING");
 wl_data_source_offer(g_clip_source, "TEXT");
 wl_data_source_offer(g_clip_source, "STRING");
 wl_data_device_set_selection(WpeWl.ddev, g_clip_source, WpeWl.last_serial);
 g_clip_we_own = 1;

 /* Own PRIMARY too, so a middle-click paste in a Wayland app gets the same
    text (the X11 backend owns both PRIMARY and CLIPBOARD on a Copy). */
 if (WpeWl.psm && WpeWl.pdev)
 {
  g_pclip_source =
    zwp_primary_selection_device_manager_v1_create_source(WpeWl.psm);
  zwp_primary_selection_source_v1_add_listener(g_pclip_source,
    &pclip_source_listener, NULL);
  zwp_primary_selection_source_v1_offer(g_pclip_source, WL_CLIP_MIME);
  zwp_primary_selection_source_v1_offer(g_pclip_source, "text/plain");
  zwp_primary_selection_source_v1_offer(g_pclip_source, "UTF8_STRING");
  zwp_primary_selection_source_v1_offer(g_pclip_source, "TEXT");
  zwp_primary_selection_source_v1_offer(g_pclip_source, "STRING");
  zwp_primary_selection_device_v1_set_selection(WpeWl.pdev, g_pclip_source,
    WpeWl.last_serial);
  g_pclip_we_own = 1;
 }
 wl_conn_flush();
 return(E_CLIP_HANDED);
}

/* How long a paste waits in silence for the owner's next bytes, and what the
   paste and the wait are called on the status line. */
#define CLIP_IDLE_MS   2000L
#define CLIP_PASTE_WORK "the paste"
#define CLIP_WAIT_WHAT "the clipboard's owner"
#define CLIP_CHUNK     4096
#define CLIP_CAP_FIRST 8192

/* What one paste has read so far. */
typedef struct
{
 char  *buf;
 size_t cap, used;
 int    progress;   /* a chunk or the end came since the wait began */
 int    ended;      /* EOF, a read error or no memory: nothing more comes */
 int    whole;      /* ... and it was EOF: the owner sent all of it */
 int64_t last_ms;  /* when the last bytes came, or the paste began */
} ClipDrain;

/**
 * clip_drain_room - Make room for @n more bytes and the end mark.
 * Return: 0, or -1 when memory ran out.
 */
static int clip_drain_room(ClipDrain *d, size_t n)
{
 size_t ncap = d->cap ? d->cap : CLIP_CAP_FIRST;
 char  *nb;

 if (d->used + n + 1 <= d->cap)
  return 0;
 while (ncap < d->used + n + 1)
  ncap *= 2;
 nb = realloc(d->buf, ncap);
 if (!nb)
  return -1;
 d->buf = nb;
 d->cap = ncap;
 return 0;
}

/**
 * clip_drain_chunk - The loop's callback: take what the clipboard's owner
 * has written, without ever waiting for more.
 */
static void clip_drain_chunk(int fd, void *data)
{
 ClipDrain *d = data;
 char       chunk[CLIP_CHUNK];
 ssize_t    n = read(fd, chunk, sizeof chunk);

 if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
  return;                        /* nothing yet: not the end, and the silence goes on */
 d->progress = 1;
 d->last_ms = wpe_clock_ms();
 if (n <= 0 || clip_drain_room(d, (size_t)n) != 0)
 {
  d->ended = 1;                  /* EOF: owner finished writing, or an error */
  d->whole = (n == 0);
  return;
 }
 memcpy(d->buf + d->used, chunk, (size_t)n);
 d->used += (size_t)n;
}

/* The paste being read (the loop's wait condition takes no argument). */
static ClipDrain *clip_drain_now;

/** clip_drain_moved - The wait's condition: bytes or the end came, or the
    compositor is gone. */
static int clip_drain_moved(void)
{
 return clip_drain_now->progress || WpeWl.lost;
}

/**
 * clip_drain_wait - Wait in the loop for the owner's next bytes.
 *
 * The silence allowed is CLIP_IDLE_MS since the last byte, however much the
 * compositor says meanwhile.
 * Return: as wpe_fd_wait_for.
 */
static int clip_drain_wait(void)
{
 long left = CLIP_IDLE_MS - (long)(wpe_clock_ms() - clip_drain_now->last_ms);

 return wpe_fd_wait_for(clip_drain_moved, left > 0 ? left : 0,
                        CLIP_WAIT_WHAT);
}

/** clip_drain_serve - The compositor's events, delivered while we wait. */
static void clip_drain_serve(void)
{
 wl_conn_dispatch(0);
}

/**
 * clip_drain_all - Read until the owner has sent all, falls silent, or Esc.
 * @d: the paste, watched by the loop.
 *
 * What the user gets: a paste stopped by Esc or by an owner that says nothing
 * for CLIP_IDLE_MS is told on the status row with how much came, as on X11;
 * half a text never looks like the whole one.
 * Return: 1 when the text is whole, else 0 with the line kept.
 */
static int clip_drain_all(ClipDrain *d)
{
 WpeWork work;
 int silent = 0, stopped = 0;

 e_work_begin(&work, CLIP_PASTE_WORK, 0);
 while (!d->ended && !silent && !stopped && !WpeWl.lost)
 {
  int how = clip_drain_wait();

  wpe_ui_trace("clip pieces wait=%d have=%lu", how, (unsigned long)d->used);
  if (how == WPE_WAIT_INPUT)
   clip_drain_serve();           /* the compositor spoke: deliver it */
  else if (how != WPE_WAIT_DONE)
   silent = 1;
  else
   d->progress = 0;              /* bytes came: wait for the next */
  if (!d->ended && e_work_stop())
   stopped = 1;
 }
 e_work_end(&work);
 if (d->whole)
  return 1;
 if (stopped)
  e_clip_unreadable_after("The paste was stopped", d->used);
 else if (WpeWl.lost)
  e_clip_unreadable_after("The display went away", d->used);
 else if (d->ended)
  e_clip_unreadable_after("No room for the paste", d->used);
 else if (d->used == 0)
  e_clip_unreadable_after("The program that holds it said nothing", 0);
 else
  e_clip_unreadable_after("The program that holds it stopped sending", d->used);
 return 0;
}

/* clip_pipe_drain - read a selection's bytes from read_fd until EOF/timeout.
   The owning client writes asynchronously, so the editor's loop reads the pipe
   and serves the compositor while we wait: a slow owner never freezes the
   editor, and nothing here sleeps or polls.  The caller has already issued
   the matching *_offer_receive() and closed the write end; the caller also
   closes read_fd.  Returns malloc'd, NUL-terminated bytes (caller frees), or
   NULL if nothing was read or not all of it came (clip_drain_all keeps the
   line that says so).  Shared by the CLIPBOARD and PRIMARY readers. */
static char *clip_pipe_drain(int read_fd, int *len)
{
 ClipDrain d;
 int       wl_fd = wpe_wlsock_wait_fd(WpeWl.display);
 int       whole;

 memset(&d, 0, sizeof d);
 wl_conn_flush();
 if (WpeWl.lost)
  return NULL;                   /* the compositor is gone: nothing more comes */
 e_fd_watch(wl_fd, POLLIN, NULL, NULL, "the clipboard");
 if (e_fd_watch(read_fd, POLLIN, clip_drain_chunk, &d, "the clipboard") != 0)
  return NULL;
 clip_fd_nonblocking(read_fd);
 clip_drain_now = &d;
 d.last_ms = wpe_clock_ms();
 d.progress = 0;
 whole = clip_drain_all(&d);
 clip_drain_now = NULL;
 wpe_fd_del(read_fd);
 if (!whole || !d.buf)
 {
  free(d.buf);
  return NULL;
 }
 d.buf[d.used] = 0;
 if (len)
  *len = (int)d.used;
 return d.buf;
}

/* e_clip_w_read_clipboard - the text another application offers on CLIPBOARD,
   malloc'd, or NULL.  Caller frees. */
static char *e_clip_w_read_clipboard(int *len)
{
 int   fds[2];
 char *res;

 if (!g_clip_offer)              /* the owner let go while PRIMARY was read */
  return NULL;
 if (pipe(fds) != 0)
  return NULL;
 wl_data_offer_receive(g_clip_offer, WL_CLIP_MIME, fds[1]);
 close(fds[1]);
 wl_conn_flush();   /* let the owner start writing */
 res = clip_pipe_drain(fds[0], len);
 close(fds[0]);
 return res;
}

/* e_clip_w_read_primary - the text another application offers on PRIMARY,
   malloc'd, or NULL.  Caller frees. */
static char *e_clip_w_read_primary(int *len)
{
 int   fds[2];
 char *res;

 if (!g_pclip_offer)             /* the owner let go while CLIPBOARD was read */
  return NULL;
 if (pipe(fds) != 0)
  return NULL;
 zwp_primary_selection_offer_v1_receive(g_pclip_offer, WL_CLIP_MIME, fds[1]);
 close(fds[1]);
 wl_conn_flush();
 res = clip_pipe_drain(fds[0], len);
 close(fds[0]);
 return res;
}

/* e_clip_w_get - Paste (e_clip_os_get): read the external owner's text.  The
   selection read follows e_clip_paste_order, as on X11: another application's
   CLIPBOARD (the ^C/^V selection of GUI apps), then its PRIMARY (middle-click
   / select-to-copy).  Returns NULL while WE own CLIPBOARD (the editor's
   internal clipboard is then the newest) or when nothing is offered.  Caller
   frees the result. */
static char *e_clip_w_get(int *len)
{
 int   order[2];
 int   count, oi;
 char *res;

 if (len)
  *len = 0;
 if (!WpeWl.display)
  return NULL;
 count = e_clip_paste_order(g_clip_we_own,
                            !g_clip_we_own && g_clip_offer != NULL,
                            !g_pclip_we_own && g_pclip_offer != NULL, order);
 for (oi = 0; oi < count; oi++)
 {
  if (order[oi] == E_CLIP_SEL_CLIPBOARD)
   res = e_clip_w_read_clipboard(len);
  else
   res = e_clip_w_read_primary(len);
  if (res || e_clip_unreadable_pending())
   return res;
 }
 return NULL;
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Bring-up and teardown
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* wl_connect_and_bind - open the display, gather globals, fail if the
   compositor lacks anything mandatory.  Returns 0 on success. */
static int wl_connect_and_bind(void)
{
 memset(&WpeWl, 0, sizeof WpeWl);
 wpe_wlframe_forget_buffer();
 WpeWl.running = 1;

 WpeWl.display = wl_display_connect(NULL);
 if (!WpeWl.display)
  return -1;

 WpeWl.registry = wl_display_get_registry(WpeWl.display);
 wl_registry_add_listener(WpeWl.registry, &registry_listener, NULL);
 wl_conn_roundtrip();   /* run registry_global for each global */

 if (!WpeWl.compositor || !WpeWl.shm || !WpeWl.wm_base)
 {
  WPE_TRACE("wayland", "compositor missing required globals "
            "(compositor=%p shm=%p xdg_wm_base=%p)\n",
            (void *)WpeWl.compositor, (void *)WpeWl.shm, (void *)WpeWl.wm_base);
  return -1;
 }

 /* Keyboard: build an xkb context, then listen to the seat.  Two extra
    roundtrips let the seat report its capabilities (-> we grab the keyboard)
    and then deliver the keymap, so WpeWl.xkb_state is ready before first use. */
 WpeWl.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
 wpe_wl_im_open(WpeWl.xkb_ctx);   /* before the first key, never on a key */
 if (WpeWl.seat)
 {
  wl_seat_add_listener(WpeWl.seat, &seat_listener, NULL);
  /* OS clipboard: a data device on this seat (the wl_data_device_manager was
     bound in the registry pass).  Selection events flow through ddev_listener. */
  if (WpeWl.ddm)
  {
   WpeWl.ddev = wl_data_device_manager_get_data_device(WpeWl.ddm, WpeWl.seat);
   wl_data_device_add_listener(WpeWl.ddev, &ddev_listener, NULL);
  }
  /* Primary selection device on the same seat (manager bound in the registry
     pass), so middle-click paste reaches the editor's copied text. */
  if (WpeWl.psm)
  {
   WpeWl.pdev = zwp_primary_selection_device_manager_v1_get_device(WpeWl.psm,
                                                                   WpeWl.seat);
   zwp_primary_selection_device_v1_add_listener(WpeWl.pdev, &pdev_listener,
                                                NULL);
  }
  wl_conn_roundtrip();   /* seat capabilities -> get_keyboard */
  wl_conn_roundtrip();   /* wl_keyboard.keymap -> xkb_state    */
 }
 return 0;
}

/* wl_create_window - create the surface and its xdg-shell toplevel, then commit
   so the compositor sends the first configure. */
static void wl_create_window(void)
{
 WpeWl.surface = wl_compositor_create_surface(WpeWl.compositor);
 WpeWl.xdg_surface = xdg_wm_base_get_xdg_surface(WpeWl.wm_base, WpeWl.surface);
 wpe_wlframe_claim_proxy(WpeWl.xdg_surface);
 xdg_surface_add_listener(WpeWl.xdg_surface, &xdg_surface_listener, NULL);
 WpeWl.xdg_toplevel = xdg_surface_get_toplevel(WpeWl.xdg_surface);
 wpe_wlframe_claim_proxy(WpeWl.xdg_toplevel);
 xdg_toplevel_add_listener(WpeWl.xdg_toplevel, &xdg_toplevel_listener, NULL);
 xdg_toplevel_set_title(WpeWl.xdg_toplevel, "xwpe");
 xdg_toplevel_set_app_id(WpeWl.xdg_toplevel, "io.codeberg.mendezr.xwpe");
 wpe_wlframe_announce_floor();

 /* Ask the compositor to draw the window frame (title bar + resize borders).
    xwpe paints no client-side decoration, so without this the toplevel is
    borderless and there is nothing for the user to grab to move or resize it. */
 if (WpeWl.deco_manager)
 {
  WpeWl.toplevel_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(
    WpeWl.deco_manager, WpeWl.xdg_toplevel);
  zxdg_toplevel_decoration_v1_set_mode(WpeWl.toplevel_deco,
    ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
 }

 wpe_wlframe_request_configure();
}

static void wl_teardown(void)
{
 wpe_wlsock_stop();            /* before the display is disconnected */
 g_wl_watched_fd = -1;
 if (WpeWl.xkb_state) xkb_state_unref(WpeWl.xkb_state);
 if (WpeWl.xkb_keymap) xkb_keymap_unref(WpeWl.xkb_keymap);
 wpe_wl_im_close();            /* its Compose table holds the context */
 if (WpeWl.xkb_ctx)    xkb_context_unref(WpeWl.xkb_ctx);
 if (g_clip_offer)     { wl_data_offer_destroy(g_clip_offer); g_clip_offer = NULL; }
 if (g_clip_source)    { wl_data_source_destroy(g_clip_source); g_clip_source = NULL; }
 if (g_pclip_offer)    { zwp_primary_selection_offer_v1_destroy(g_pclip_offer); g_pclip_offer = NULL; }
 if (g_pclip_source)   { zwp_primary_selection_source_v1_destroy(g_pclip_source); g_pclip_source = NULL; }
 if (WpeWl.pdev)       zwp_primary_selection_device_v1_destroy(WpeWl.pdev);
 if (WpeWl.psm)        zwp_primary_selection_device_manager_v1_destroy(WpeWl.psm);
 if (WpeWl.ddev)       wl_data_device_destroy(WpeWl.ddev);
 if (WpeWl.ddm)        wl_data_device_manager_destroy(WpeWl.ddm);
 free(g_clip_text); g_clip_text = NULL; g_clip_len = 0; g_clip_we_own = 0;
 g_pclip_we_own = 0;
 if (g_cursor_surface) { wl_surface_destroy(g_cursor_surface); g_cursor_surface = NULL; }
 if (g_cursor_theme)   { wl_cursor_theme_destroy(g_cursor_theme); g_cursor_theme = NULL; g_cursor = NULL; }
 if (WpeWl.keyboard)   wl_keyboard_release(WpeWl.keyboard);
 if (WpeWl.pointer)    wl_pointer_release(WpeWl.pointer);
 wpe_wlframe_teardown_buffer();
 if (WpeWl.toplevel_deco) zxdg_toplevel_decoration_v1_destroy(WpeWl.toplevel_deco);
 if (WpeWl.deco_manager)  zxdg_decoration_manager_v1_destroy(WpeWl.deco_manager);
 if (WpeWl.xdg_toplevel)  xdg_toplevel_destroy(WpeWl.xdg_toplevel);
 if (WpeWl.xdg_surface)   xdg_surface_destroy(WpeWl.xdg_surface);
 wpe_wlframe_teardown_queue();
 if (WpeWl.surface)       wl_surface_destroy(WpeWl.surface);
 if (WpeWl.wm_base)       xdg_wm_base_destroy(WpeWl.wm_base);
 if (WpeWl.display)       wl_display_disconnect(WpeWl.display);
 g_wl_conn_armed = 0;
 wpe_wlkeys_end();
 wl_ptr_fifo_end();
 memset(&WpeWl, 0, sizeof WpeWl);
 wpe_wlframe_forget_buffer();
}

/**
 * wl_show_first_frame - Take the compositor's first configure and show the
 * bring-up frame.
 *
 * The window then opens at the size the compositor gives it, also on a small
 * or fullscreen output, and the first commit already fits.
 *
 * Return: 0 once a frame is shown, -1 when the window was closed, the
 * connection failed or no buffer could be made.
 */
static int wl_show_first_frame(void)
{
 int cols, rows;

 if (wpe_wlframe_wait_configure() != 0)
  return -1;
 wpe_wlframe_apply(&cols, &rows);
 wpe_wlframe_finish();
 return wpe_wlframe_shown() ? 0 : -1;
}

/* wl_selftest - connect, map a window, paint, dump the buffer, tear down and
   exit.  Headless bring-up verification only (XWPE_WL_SELFTEST=path); it never
   hands control to the editor, so it is independent of the not-yet-wired
   input/render path. */
static void wl_selftest(const char *dump_path)
{
 int rc = 1;

 if (wl_connect_and_bind() != 0)
 {
  WPE_TRACE("wayland", "selftest: no usable compositor\n");
  fprintf(stderr, "xwpe wayland selftest: no usable compositor\n");
  _exit(2);
 }
 wpe_wlframe_init(WPE_WL_DEF_COLS * WPE_WL_DEF_CW, WPE_WL_DEF_ROWS * WPE_WL_DEF_CH,
                  WPE_WL_DEF_CW, WPE_WL_DEF_CH);
 wl_create_window();

 /* Keyboard came up during connect/bind (seat + keymap roundtrips). */
 fprintf(stderr, "xwpe wayland selftest: keyboard=%s xkb_keymap=%s pointer=%s\n",
         WpeWl.keyboard ? "yes" : "no",
         WpeWl.xkb_state ? "received" : "none",
         WpeWl.pointer ? "yes" : "no");

 /* Drive the protocol until the first frame is painted. */
 if (wl_show_first_frame() == 0)
 {
  /* Bring up the Cairo/wl_shm renderer and paint a real cell grid, so the dump
     verifies glyph rendering (W2), not just the flat fill (W1). */
  if (wpe_render_wayland_init() == 0)
  {
   wl_selftest_fill_grid();
   e_w_render_dirty_cells(1);
   WpeRender.flush_all();
  }
  wl_conn_roundtrip();   /* let the commit reach the server */
  rc = wpe_wl_dump_ppm(dump_path);
  WPE_TRACE("wayland", "selftest: %dx%d painted, dumped '%s' rc=%d\n",
            WpeWl.width, WpeWl.height, dump_path, rc);
  fprintf(stderr, "xwpe wayland selftest: %dx%d painted, cell %dx%d, dump rc=%d -> %s\n",
          WpeWl.width, WpeWl.height, WpeRender.font_width, WpeRender.font_height,
          rc, dump_path);
 }
 wl_teardown();
 _exit(rc == 0 ? 0 : 3);
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  SCREENCELL -> pixels (the same decode the X11 backend does in
  e_x_render_cell / e_x_render_dirty_cells, routed through WpeRender)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* e_w_render_cell - paint one cell.  sc 1..12 are box-drawing/scrollbar glyphs;
   sc>12 (and not a plain space) is text encoded to UTF-8; everything else is a
   blank filled with the background colour. */
static void e_w_render_cell(int sc, int px, int py, int cw, int fg_idx, int bg_idx)
{
 if (sc >= 1 && sc <= 12)
 {
  WpeRender.draw_acs(sc, px, py, fg_idx, bg_idx);
 }
 else if (sc == WR_GLYPH_LOCK && WpeRender.draw_lock)
 {
  WpeRender.draw_lock(px, py, cw, fg_idx, bg_idx);
 }
 else if (sc > 12 && sc != ' ')
 {
  unsigned char u8[WPE_CELL_UTF8_MAX];
  int u8len = wpe_cell_utf8(sc, u8);

  WpeRender.draw_text(px, py, (const char *)u8, u8len, cw, fg_idx, bg_idx);
 }
 else
 {
  WpeRender.draw_rect(px, py, WpeRender.font_width * cw, WpeRender.font_height, bg_idx);
 }
}

/* e_w_render_dirty_cells - repaint cells that changed since the last frame
   (force=1 repaints all).  Byte-for-byte the X11 walk: skip wide-char spacers,
   decode the attribute to fg/bg (honouring the semantic-token truecolor flag),
   and shadow into altschirm. */
static void e_w_render_dirty_cells(int force)
{
 int i, j;

 for (i = 0; i < MAXSLNS; i++)
  for (j = 0; j < MAXSCOL; j++)
  {
   int _n = i * MAXSCOL + j;
   int sc, sa;

   if (schirm[_n].flags & CELL_WIDE_SPACER)
   {
    if (!force)
     altschirm[_n] = schirm[_n];
    continue;
   }
   sc = e_gt_char(j, i);
   sa = e_gt_col(j, i);
   if (force || sc != altschirm[_n].ch || sa != altschirm[_n].attr
       || schirm[_n].flags != altschirm[_n].flags)
   {
    e_w_render_cell(sc, WpeRender.font_width * j, WpeRender.font_height * i,
                    (schirm[_n].flags & CELL_WIDE) ? 2 : 1,
                    ATTR_IS_TC(sa) ? 16 + ATTR_TC_SLOT(sa) : ATTR_BASE(sa) % 16,
                    ATTR_BASE(sa) / 16);
    altschirm[_n] = schirm[_n];
   }
  }
}

/* wl_selftest_fill_grid - populate the screen-cell grid for the headless render
   test: a defined black background plus a white-on-blue banner, so the dumped
   buffer carries both a known background colour and real rendered glyphs. */
static void wl_selftest_fill_grid(void)
{
 const char *msg = "XWPE WAYLAND OK";
 int cols = WpeWl.width / WpeRender.font_width;
 int rows = WpeWl.height / WpeRender.font_height;
 size_t total, n;
 int i;

 if (wpe_grid_take(cols, rows) == WPE_GRID_KEPT)
 {
  fprintf(stderr, "wayland selftest: no memory for a grid of %d x %d\n",
          cols, rows);
  exit(1);
 }
 cols = MAXSCOL;
 total = wpe_grid_cells();
 for (n = 0; n < total; n++)
 {
  schirm[n].ch = ' ';
  schirm[n].attr = 0 * 16 + 7;     /* fg light-gray on bg black */
  schirm[n].flags = 0;
 }
 for (i = 0; msg[i] && (2 + i) < cols; i++)
 {
  int idx = 1 * cols + (2 + i);    /* banner on row 1, from column 2 */
  schirm[idx].ch = (unsigned char)msg[i];
  schirm[idx].attr = 4 * 16 + 15;  /* fg white (15) on bg dark-slate-blue (4) */
 }
}

/* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - *\
  Interactive backend (the e_w_* function-pointer targets)
\* - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */

/* Paint one cell, optionally inverting fg/bg for the text cursor (mirrors the
   X11 e_xft_paint_cursor_cell decode). */
static void e_w_render_one(int x, int y, int invert)
{
 int n, sc, sa, base, fg, bg, cw;

 /* The text cursor can transiently sit off the visible grid -- e.g. while a
    buffer edit such as Undo rescrolls the viewport, cur_x/cur_y (or the saved
    old_cursor_x/y being restored) can be negative or past the last row/column.
    An X Drawable clips the pixels, but the cell is read from the grid's planes
    on both backends, and this one also writes straight into the wl_shm buffer:
    an off-grid cell would read outside the planes and fill pixels outside the
    buffer.  Skip it -- an off-screen cursor has nothing to paint. */
 if (x < 0 || x >= MAXSCOL || y < 0 || y >= MAXSLNS)
  return;

 n  = y * MAXSCOL + x;
 sc = e_gt_char(x, y);
 sa = e_gt_col(x, y);
 base = ATTR_BASE(sa);
 fg = invert ? base / 16
             : (ATTR_IS_TC(sa) ? 16 + ATTR_TC_SLOT(sa) : base % 16);
 bg = invert ? base % 16 : base / 16;
 cw = (schirm[n].flags & CELL_WIDE) ? 2 : 1;

 e_w_render_cell(sc, WpeRender.font_width * x, WpeRender.font_height * y, cw, fg, bg);
}

/* A block stands on old_cursor_x/y and has not been given back. */
static int s_w_block_drawn;

/** e_w_draw_block - Draw the cursor where it is, and note that it stands there. */
static void e_w_draw_block(void)
{
 e_w_render_one(cur_x, cur_y, 1);
 old_cursor_x = cur_x;
 old_cursor_y = cur_y;
 s_w_block_drawn = 1;
}

/* Draw the block cursor as a reverse-video cell, restoring the one it left: also
   when the cursor goes off, so no solid block stays behind a closed box. */
static void e_w_show_cursor(void)
{
 if (s_w_block_drawn &&
     (!cur_on || old_cursor_x != cur_x || old_cursor_y != cur_y))
 {
  e_w_render_one(old_cursor_x, old_cursor_y, 0);
  s_w_block_drawn = 0;
 }
 if (cur_on)
  e_w_draw_block();
}

/**
 * e_w_repaint_frame - Draw every screen cell again into the current buffer.
 *
 * Used by the frame owner when it replaced the buffer without the grid
 * changing, so a user who nudges a maximized window by a few pixels still
 * sees the whole editor, cursor included, and not a black frame.
 */
static void e_w_repaint_frame(void)
{
 if (!schirm || !altschirm)
  return;
 e_w_render_dirty_cells(1);
 wpe_render_wayland_chrome();     /* the scrollbars over the cells, under the cursor */
 if (cur_on)
  e_w_draw_block();
}

/**
 * e_w_click_screen_shows - Tell the click owner which presses were made before
 * the screen as it is now could be seen.
 *
 * What the user gets: a click made on a list that was still there never acts
 * on what the list covered.  After a round trip the compositor has the frame,
 * and every press made before that has been heard.
 */
static void e_w_click_screen_shows(void)
{
 wl_conn_roundtrip();
 e_click_screen_shows(g_ptr_press_heard != 0, g_ptr_press_heard);
}

static int e_w_refresh(void)
{
 if (!schirm || !WpeWl.pixels)
  return 0;
 e_w_render_dirty_cells(0);
 wpe_render_wayland_chrome();     /* the scrollbars over the cells, under the cursor */
 e_w_show_cursor();
 if (WpeRender.flush_all)
  WpeRender.flush_all();
 /* Headless screenshot: when XWPE_WL_DUMP is set, mirror every painted frame to
    that PPM (atomically) so a test can read the current screen at any time --
    no signal/thread coordination needed. */
 if (g_wl_dump_path && *g_wl_dump_path)
 {
  char tmp[WPE_PATH_SIZE];
  snprintf(tmp, sizeof tmp, "%s.tmp", g_wl_dump_path);
  if (wpe_wl_dump_ppm(tmp) == 0)
   rename(tmp, g_wl_dump_path);
 }
 if (e_click_screen_ask())
  e_w_click_screen_shows();
 return 0;
}

/**
 * e_w_take_next - The next key or click the compositor delivered, taken,
 * with what it was.
 * @key: receives the key, or a click as a negative code.
 *
 * What the user gets: the one place the queue and the pending click are read
 * for presses.  Keys and clicks come in the order the user made them, as
 * X11's one event queue gives them: a letter typed behind a click lands where
 * the click put the cursor.  Each click or wheel step has the cell and
 * modifiers it was made with; a
 * wheel step is answered as a wheel step with its scroll code, so the key
 * loop's turn can keep it and a loop that only wants typing does not take it
 * for a key.
 * Return: WPE_TYPED_NONE, WPE_TYPED_KEY or WPE_TYPED_WHEEL (the key is its
 * scroll code).
 */
static int e_w_take_next(int *key)
{
 int code = 0;
 WlPtrEvent pointer;

 if (!wl_ptr_fifo_due())           /* a click made before a key is read before it */
  code = wpe_wlkeys_next();
 if (code != 0)
 {
  *key = code;
  return WPE_TYPED_KEY;
 }
 if (!wl_ptr_fifo_pop(&pointer))
  return WPE_TYPED_NONE;
 code = pointer.code;
 if (code < 0)
 {
  *key = code;
  return WPE_TYPED_KEY;
 }
 if (code > 0)
 {
  *key = code;
  return WPE_TYPED_WHEEL;
 }
 return WPE_TYPED_NONE;
}

/**
 * e_w_take_press - The next key or click the compositor delivered, taken, or 0.
 *
 * As on X11, a click is a negative code and a wheel step is taken with
 * nothing returned for it: a loop that only wants typing sees neither.
 */
static int e_w_take_press(void)
{
 int key = 0;

 if (e_w_take_next(&key) == WPE_TYPED_KEY)
  return key;
 return 0;
}

/**
 * e_w_key_take - Wayland's answer to wpe_paint_take_key: the key the user
 * typed, taken without waiting, or 0.
 * @want: WPE_PAINT_ANY_KEY for the next key or click; or one key, taken only
 * if it was typed.
 *
 * The compositor's pending events are read first (without waiting), so a
 * line and a Ctrl-C typed for a program the Run menu started reach it, and
 * Esc stops a short command, as on X11.
 * Return: the key, or 0.
 */
static int e_w_key_take(int want)
{
 if (!WpeWl.display)
  return 0;
 wl_pump_once(0);
 if (want == WPE_PAINT_ANY_KEY)
  return e_w_take_press();
 return wl_key_take(want);
}

/**
 * e_w_take_noted_resize - Take the newest configure for a loop that reads no
 * keys (a program's run, a scrollbar drag).
 *
 * The compositor's pending events are read without waiting, then the size is
 * taken as the key reader takes it at its top.  What the user gets: the
 * window of a running program or of a drag follows the window the moment it
 * is resized, not when the loop ends.
 * Return: non-zero when the desk was laid out for a new size.
 */
static int e_w_take_noted_resize(void)
{
 if (!WpeWl.display)
  return 0;
 wl_pump_once(0);
 return wl_take_pending_size();
}

/**
 * e_w_type_ahead_drop - Wayland's part of a question: drop what was typed
 * before it.
 * @pasted: not set; a paste on Wayland is a key the question drops.
 *
 * What the user gets: keys and clicks typed before a question was shown are
 * not its answer.  The editor's output is sent and the compositor has
 * answered it (the roundtrip), and what the user did before that sits in
 * the key queue by then, so the queue and the pending click are emptied.
 * One thing differs from the other displays: a held key repeats from the
 * editor's own timer here, so the timer is disarmed and the held key stops
 * repeating until it is pressed again.  A resize or a close stays with the
 * frame owner and is applied at the top of the key reader as always.
 * Return: how many key and button presses went.
 */
static void e_w_settle_output(void);

static int e_w_type_ahead_drop(int *pasted)
{
 int dropped;

 (void)pasted;
 if (!WpeWl.display)
  return 0;
 e_w_settle_output();
 dropped = wpe_wlkeys_drop_all();
 dropped += wl_ptr_fifo_presses();
 wl_ptr_fifo_clear();
 wl_repeat_disarm();
 wpe_wl_im_reset("type-ahead dropped");
 return dropped;
}

/**
 * e_w_settle_output - Let what the editor sent finish on the compositor.
 *
 * What the user gets: the compositor has answered what the editor drew (the
 * roundtrip), and what the user did before the words of the box sits in the
 * key queue by then.  The one body both the question's drop and the waiting
 * box's settle use.
 */
static void e_w_settle_output(void)
{
 if (!WpeWl.display)
  return;
 e_refresh();
 wl_conn_roundtrip();
}

/** e_w_type_ahead_settle - Wayland's part of a waiting box: see e_u_type_ahead_settle. */
static void e_w_type_ahead_settle(void)
{
 e_w_settle_output();
}

/**
 * e_w_typed_take - Wayland's part of a waiting box: see e_u_typed_take.
 * @key: receives the key, or a click as a negative code.
 *
 * What the user gets: a waiting box keeps what was typed before it.  The
 * compositor's pending events are read first, then the queue is taken as the
 * key taker takes it.  The repeat timer is left armed: a key held down goes
 * on repeating, and its repeats are the box's.
 * Return: a WPE_TYPED_* kind.
 */
static int e_w_typed_take(int *key)
{
 if (!WpeWl.display)
  return WPE_TYPED_NONE;
 wl_pump_once(0);
 if (!WpeWl.running)              /* xdg_toplevel.close: the close button is heard by the box as Alt-X is */
 {
  WpeWl.running = 1;
  *key = WPE_RESULT_QUIT;
  return WPE_TYPED_KEY;
 }
 return e_w_take_next(key);
}

/**
 * wl_watch_display - Let the shared loop wake for the compositor's events.
 *
 * Asked again on every key read, as the X11 backend does, so the keyboard
 * comes back as soon as a stream closes if every slot was taken; meanwhile
 * the waits are cut short and keys are still read.
 */
static void wl_watch_display(void)
{
 int fd = wpe_wlsock_wait_fd(WpeWl.display);

 if (g_wl_watched_fd >= 0 && g_wl_watched_fd != fd)
 {
  wpe_fd_del(g_wl_watched_fd);   /* the reader ended by itself: its pipe is no more */
  wpe_ui_trace("wl reader ended, watching the socket");
 }
 g_wl_watched_fd = fd;
 g_wl_keyboard_watched = (e_fd_watch(fd, POLLIN, NULL, NULL, "the keyboard") == 0);
}

/**
 * wl_tell_refused_keys - Tell the user, once, that typed keys were lost.
 *
 * The key queue (we_wlkeys.c) refuses a key only at its ceiling or when the
 * system gave it no memory, and it never paints, because it can be asked to
 * store a key from inside a repaint.  The reader says it here, at its next
 * turn: the user learns that some of what was typed did not arrive, instead
 * of finding the text short.  Nothing is said when nothing was refused.
 */
static void wl_tell_refused_keys(void)
{
 char line[128];
 int refused = wpe_wlkeys_refused_take();

 if (refused == 0)
  return;
 WPE_FMT_SHOWN(line,
               "%d keys were typed faster than the editor could take them and are lost",
               refused);
 wpe_ui_trace("keys refused notice %s", line);
 e_status_say_when_free(line);
}

/**
 * wl_trace_key_counts - Write the key queue's counters to the trace.
 *
 * Called when the reader finds no key waiting, so a test that waits on the
 * trace sees the line once the burst is taken; only when a counter moved
 * since the last line.  Nothing is written when XWPE_UI_TRACE is unset.
 */
static void wl_trace_key_counts(void)
{
 static long last_added = -1;
 long added, taken, refused, dropped;

 wpe_wlkeys_counts(&added, &taken, &refused, &dropped);
 if (added == last_added)
  return;
 last_added = added;
 wpe_ui_trace("wl keys added=%ld taken=%ld refused=%ld dropped=%ld",
              added, taken, refused, dropped);
}

/* Blocking key read: pump the Wayland fd through xwpe's shared poll loop (so
   LSP/DAP fds keep being serviced) until a translated key is queued.  A 0-ms
   poll on just the wl fd after wpe_fd_poll() tells us whether to read+dispatch
   or merely dispatch what is already buffered -- never blocking on the wl fd
   when the poll actually woke for some other descriptor. */
static int e_w_getch(void)
{
 int code;
 WlPtrEvent pointer;              /* the oldest click or wheel step waiting */
 WpeWaitMark wait_mark;           /* what the owner had seen before the wait */
 int notice;                      /* what the owner says happened during it */

 e_refresh();

 /* Headless UI verification: once the editor has consumed the requested number
    of keys (0 = the initial frame), dump the rendered buffer and exit.  Proves
    the whole backend -- and, with XWPE_WL_UIDUMP_AFTER>0 + injected keystrokes,
    the live input path -- without needing an interactive terminal. */
 if (g_wl_uidump && g_wl_keys_seen >= g_wl_dump_after)
 {
  const char *path = g_wl_uidump;
  g_wl_uidump = NULL;
  wl_conn_roundtrip();
  wpe_wl_dump_ppm(path);
  fprintf(stderr, "xwpe wayland UI dump -> %s (%dx%d, cell %dx%d, after %d keys)\n",
          path, WpeWl.width, WpeWl.height,
          WpeRender.font_width, WpeRender.font_height, g_wl_keys_seen);
  _exit(0);
 }

 wl_watch_display();

 for (;;)
 {
  wl_conn_dispatch(0);
  /* The place a pending resize is applied for a reader of keys: the top of
     the input loop, never from inside a pump/repaint (see wl_pump_once).  A
     configure read by any nested pump waits on the frame owner's queue for
     the next pass here.  The one other caller is e_w_take_noted_resize, for
     the loops that read no keys (a run, a drag); it too is never called
     inside a paint or a callback (wpe_paint_loop_resized). */
  if (wl_take_pending_size())
   return WPE_RESIZE;

  wl_tell_refused_keys();

  if (!wl_ptr_fifo_due())          /* a click made before a key is read before it */
  {
   code = wpe_wlkeys_next();
   if (code != 0)
   {
    g_wl_keys_seen++;
    return code;
   }
  }
  wl_trace_key_counts();
  if (wl_ptr_fifo_pop(&pointer))   /* a button press (-bit) or wheel step */
  {
   code = pointer.code;
   if (g_wl_mousetest)             /* headless mouse-path verification */
   {
    fprintf(stderr, "WL_MOUSE code=%d cell=%d,%d mods=%d\n",
            code, e_mouse.x, e_mouse.y, e_mouse.k);
    _exit(0);
   }
   return code;
  }
  if (!WpeWl.running && wpe_paint_modal_depth() > 0 && wpe_endwork_asking())
   WpeWl.running = 1;              /* the question is open: the same request again does nothing */
  if (!WpeWl.running && wpe_paint_modal_depth() == 0)   /* xdg_toplevel.close */
  {
   extern int e_quit(FENSTER *);
   WpeWl.running = 1;
   e_quit(WpeEditor->f[WpeEditor->mxedt]);
   e_paint_after_close_box();
   continue;
  }
  /* Another box is open: the close waits for it and asks when the editor's own
     loop has the screen again. */
  wait_mark = wpe_paint_wait_begin();
  wl_pump_once(1);                 /* block in the shared poll, then dispatch */
  /* A build that ended while the editor waited can put another window on
     top, and an answer can wait for the key loop's turn.  No physical key
     was consumed, so the wait says so with a code of its own and the key
     loop goes round; a configure that arrived at the same time is still
     pending and is applied at the top of the next turn, as WPE_RESIZE above
     is.  A box that owns the screen keeps both behind itself, so only the
     editor's own loops, at depth 0, are told. */
  notice = wpe_paint_wait_notice(&wait_mark);
  if (notice)
   return notice;
 }
}

/**
 * e_w_screen_reset - Start the screen again at the size in use.
 *
 * The slot the desk's repaint calls (e_u_screen_reset): forget the cursor,
 * blank the grid's four planes (the owner's, already at this size) and match
 * the wl_shm buffer to the grid.  Mirrors e_x_screen_reset minus the X
 * pixmap.  It allocates nothing for the grid, so nothing here can be refused.
 */
static void e_w_screen_reset(void)
{
 old_cursor_x = cur_x;
 old_cursor_y = cur_y;
 wpe_grid_wipe();

 if (WpeWl.shm && WpeRender.font_width > 0)
  wpe_wlframe_fit_buffer(MAXSCOL, MAXSLNS);
}

/**
 * e_w_note_grid_clamp - Note a surface that holds more cells than the grid.
 * @cols: @rows: the grid the frame owner gives, inside the owner's ceiling.
 *
 * What the user gets: a window wider or taller than the editor's ceiling
 * shows the cells past it as the frame's own remainder colour, and the editor
 * says once, at the next key read, what the surface asked for and what it
 * uses.
 */
static void e_w_note_grid_clamp(int cols, int rows)
{
 int asked_cols, asked_rows;

 if (WpeRender.font_width <= 0 || WpeRender.font_height <= 0)
  return;
 asked_cols = WpeWl.width / WpeRender.font_width;
 asked_rows = WpeWl.height / WpeRender.font_height;
 if (asked_cols > cols || asked_rows > rows)
  wpe_grid_note_clamp(asked_cols, asked_rows, cols, rows);
}

/**
 * e_w_serve_display - Read and dispatch the compositor's events while the
 * editor waits for something else (a command run in a window of its own),
 * so the compositor does not find the editor's window unresponsive.
 *
 * Keys and clicks stay queued for the editor's own reader.
 */
static void e_w_serve_display(void)
{
 if (!WpeWl.display)
  return;
 wl_pump_once(0);
 wpe_wlframe_serve();
}

/**
 * e_w_focus_editor - Nothing to do after a debug start: a Wayland client
 * cannot take the keyboard.
 *
 * The compositor alone decides which window has the keyboard.  A client can
 * only ask, through xdg-activation-v1 with a token tied to a recent input
 * event, and the compositor may refuse.  So the editor stays as the
 * compositor left it, and the user clicks into it if the debugger's terminal
 * has the keyboard.
 */
static void e_w_focus_editor(void)
{
 wpe_ui_trace("focus_editor: a client cannot take the keyboard, nothing to do");
}

/**
 * e_w_raise_editor - Nothing to do after a debug stop: a Wayland client
 * cannot raise its window.
 *
 * Stacking and the keyboard belong to the compositor, which a client can
 * only ask through xdg-activation-v1 (and the compositor may refuse).  The
 * stop is still shown in the editor's window.
 */
static void e_w_raise_editor(void)
{
 wpe_ui_trace("raise_editor: a client cannot raise its window, nothing to do");
}

/* Pump Wayland events once: block in the shared poll loop first when `block`,
   then read-and-dispatch if the wl fd has data, else dispatch what is buffered
   (never blocking on the wl fd when the poll woke for another descriptor). */
static void wl_pump_once(int block)
{
 wl_conn_dispatch(block);

 /* Deliberately does NOT apply a pending resize here.  wl_pump_once is also
    reached from fk_w_mouse and fk_w_hold_wait, which the editor calls from
    inside a repaint; running the relayout from here would re-enter it.  The
    resize is applied only at the top of the e_w_getch loop -- a single,
    top-level point, like X11 handling ConfigureNotify in its event loop. */
}

/* fk_w_mouse - report the current pointer state, exactly like the X11
   fk_x_mouse: a single NON-BLOCKING poll.  The incoming g[0] (the editor's
   "wait for press/release/poll" hint) is IGNORED -- fk_x_mouse ignores it too
   and never blocks; the drag loop in we_mouse.c does its own looping on g[1].
   On return g[0]=g[1]=the held-button mask, g[2]/g[3]=position in 1/8-cell units.

   Blocking on g[0] was wrong and caused a 100%-CPU hang: at startup we_main.c
   calls fk_mouse with g[0]=1 BEFORE e_w_getch has registered the wl fd, so a
   wait-loop's wpe_fd_poll() (no fds yet) returned instantly and spun forever --
   the editor never reached its input loop. */
static int fk_w_mouse(int *g)
{
 if (!g)
  return 0;

 /* The editor calls fk_mouse from inside a repaint (e_repaint_desk), so this
    pump runs re-entrantly.  wl_pump_once only dispatches -- it does NOT apply a
    pending resize (that is confined to the e_w_getch loop) -- so a configure or
    key that arrives here is merely queued, never acted on mid-repaint. */
 /* A poll forgets nothing, as XQueryPointer leaves X11's queue as it is: a
    click or wheel step heard while a repaint polls is delivered to the key
    reader afterwards.  What is forgotten is decided by the hold alone
    (fk_w_grab_pointer, fk_w_hold_wait). */
 if (WpeWl.display)
  wl_pump_once(0);     /* absorb pending pointer events, never block */
 /* No release will ever come from a compositor that is gone.  The editor
    polls here in loops that wait for the button to be let go (a click on the
    scrollbar's track); with the button reported held they would spin and
    never reach the wait that ends the editor. */
 if (WpeWl.lost)
  g_ptr_btn = 0;

 g[0] = g_ptr_btn;
 g[1] = g_ptr_btn;
 g[2] = WpeRender.font_width  ? (g_ptr_px * 8) / WpeRender.font_width  : 0;
 g[3] = WpeRender.font_height ? (g_ptr_py * 8) / WpeRender.font_height : 0;
 /* The same answer as the X11 backend's: the missing button is the loss, not
    a release. */
 if (WpeWl.lost)
  return E_MOUSE_DISPLAY_LOST;
 return g[1];
}

/* Wayland has no explicit pointer grab: between a button press and its release
   the compositor delivers every pointer event to the focused surface (an
   implicit grab), so a scrollbar drag needs no XGrabPointer equivalent and
   the slot does nothing.  What a hold forgets is decided by fk_w_hold_wait,
   as on X11 where the hold takes and drops the pointer events it finds
   queued (e_x_hold_take_queued); a poll forgets nothing. */
static int fk_w_grab_pointer(int on)
{
 (void)on;
 return 0;
}

/**
 * wl_conn_hold_dispatch - Serve the compositor while a button is held: send,
 * wait in the shared loop for at most @bound_ms, read, deliver.
 * @bound_ms: the longest wait, or -1 for none but the timers'.
 *
 * What the user gets: the pointer reaches the held-button loop, and the end
 * request, a child's end and the debugger's stream are served within one
 * wait.  The wait is the editor's shared one (e_fd_hold_wait), never a
 * loop of its own.  A compositor that is gone is noticed here, as in
 * wl_conn_dispatch.
 */
static void wl_conn_hold_dispatch(int bound_ms)
{
 if (!WpeWl.display)
  return;
 wl_conn_flush();
 e_fd_hold_wait(g_wl_keyboard_watched, bound_ms);
 if (WpeWl.lost)
  return;
 if (wl_conn_read_deliver() < 0)
  wl_conn_lost();
}

/**
 * fk_w_hold_wait - Wait for the pointer while a button is held (Wayland).
 * @bound_ms: the longest wait, or -1.
 *
 * Wayland has no synchronous pointer query, so the wait is the one place the
 * connection is read: the listeners keep the held mask and the position
 * (fk_w_mouse reports them).  A configure is only noted by the pump, and the
 * hold's owner takes it at its one point.  A key typed ends the hold without
 * being read (the click chooses nothing) and stays in the key owner's queue
 * for the reader after the hold, once.
 * Return: E_HOLD_WAKE_POINTER when the pointer spoke, E_HOLD_WAKE_KEY when a
 * key was typed, E_HOLD_WAKE_LOST when the compositor is gone, else
 * E_HOLD_WAKE_NOTHING.
 */
static EHoldWake fk_w_hold_wait(int bound_ms)
{
 unsigned long before = g_ptr_events;
 unsigned long releases_before = g_ptr_releases;
 int woke_pointer;

 if (!WpeWl.display || WpeWl.lost)
  return E_HOLD_WAKE_LOST;
 /* A press of another button or a wheel step made during the hold is not
    the key reader's after it: X11's hold takes and drops the pointer events
    it finds queued, also when a key waits (e_x_hold_first_decisive gives way
    to e_x_hold_take_queued).  What is already queued is such an event: it is
    dropped, and is the pointer's wake unless a key waits. */
 woke_pointer = wl_ptr_fifo_drop_held();
 if (wpe_wlkeys_waiting() > 0)
  return E_HOLD_WAKE_KEY;
 if (woke_pointer)
  return E_HOLD_WAKE_POINTER;
 wl_conn_hold_dispatch(bound_ms);
 if (WpeWl.lost)
  return E_HOLD_WAKE_LOST;
 wl_ptr_fifo_drop_held();         /* what this wake heard, also before a key */
 /* A release heard before the key is the pointer's word; the key waits and
    ends the next wait. */
 if (wpe_wlkeys_waiting() > 0 &&
     !(g_ptr_releases != releases_before && !g_ptr_release_after_key))
  return E_HOLD_WAKE_KEY;
 if (g_ptr_events != before)
  return E_HOLD_WAKE_POINTER;
 return E_HOLD_WAKE_NOTHING;
}

static void e_w_display_end(void) { wl_teardown(); }

/* wl_keytest - deterministic, compositor-free check of keysym_to_xwpe (the
   bug-prone translation that has to agree with the X11 path).  Drives a table
   of (keysym, produced UTF-8, modifiers) -> expected xwpe code and reports.
   Gated by XWPE_WL_KEYTEST; exits non-zero on any mismatch. */
static void wl_keytest(void)
{
 static const struct {
  xkb_keysym_t sym; const char *u8; int len, ctrl, shift, alt, want;
  const char *name;
 } t[] = {
  { XKB_KEY_a,           "a",    1, 0,0,0, 'a',      "a"          },
  { XKB_KEY_Z,           "Z",    1, 0,0,0, 'Z',      "Z"          },
  { XKB_KEY_Up,          "",     0, 0,0,0, CUP,      "Up"         },
  { XKB_KEY_Down,        "",     0, 0,0,0, CDO,      "Down"       },
  { XKB_KEY_Left,        "",     0, 0,0,0, CLE,      "Left"       },
  { XKB_KEY_Right,       "",     0, 0,0,0, CRI,      "Right"      },
  { XKB_KEY_Home,        "",     0, 0,0,0, POS1,     "Home"       },
  { XKB_KEY_End,         "",     0, 0,0,0, ENDE,     "End"        },
  { XKB_KEY_Prior,       "",     0, 0,0,0, BUP,      "PgUp"       },
  { XKB_KEY_Next,        "",     0, 0,0,0, BDO,      "PgDn"       },
  { XKB_KEY_F1,          "",     0, 0,0,0, F1,       "F1"         },
  { XKB_KEY_F10,         "",     0, 0,0,0, F10,      "F10"        },
  { XKB_KEY_F1,          "",     0, 0,1,0, F1 + 512, "Shift+F1"   },
  { XKB_KEY_F2,          "",     0, 0,0,1, AF2,      "Alt+F2"     },
  { XKB_KEY_F3,          "",     0, 1,0,0, CF3,      "Ctrl+F3"    },
  { XKB_KEY_Left,        "",     0, 1,0,0, CCLE,     "Ctrl+Left"  },
  { XKB_KEY_Delete,      "\177", 1, 0,0,0, ENTF,     "Delete"     },
  { XKB_KEY_Delete,      "\177", 1, 0,0,1, AltDel,   "Alt+Delete" },
  { XKB_KEY_BackSpace,   "\010", 1, 0,0,0, CtrlH,    "BackSpace"  },
  { XKB_KEY_ISO_Left_Tab,"",     0, 0,1,0, WPE_BTAB, "Shift+Tab"  },
  { XKB_KEY_Help,        "",     0, 0,0,0, HELP,     "Help"       },
  { XKB_KEY_Break,       "",     0, 0,0,0, CtrlBrk,  "Break"      },
  { XKB_KEY_Break,       "",     0, 1,0,0, CtrlBrk,  "Ctrl+Break" },
  { XKB_KEY_Pause,       "",     0, 1,0,0, CtrlBrk,  "Ctrl+Pause" },
  { XKB_KEY_Pause,       "",     0, 0,0,0, 0,        "Pause alone" },
  /* the chords the Debug menu shows, and the keys the terminal and X11 read the same way */
  { XKB_KEY_F2,          "",     0, 1,0,0, CF2,      "Ctrl+F2"    },
  { XKB_KEY_F7,          "",     0, 1,0,0, CF7,      "Ctrl+F7"    },
  { XKB_KEY_F8,          "",     0, 1,0,0, CF8,      "Ctrl+F8"    },
  { XKB_KEY_F10,         "",     0, 1,0,0, CF10,     "Ctrl+F10"   },
  { XKB_KEY_F10,         "",     0, 0,1,0, SF10,     "Shift+F10"  },
  { XKB_KEY_F5,          "",     0, 0,0,1, AF5,      "Alt+F5"     },
  { XKB_KEY_F11,         "",     0, 0,0,0, F11,      "F11"        },
  { XKB_KEY_L5,          "",     0, 0,0,0, FRONT,    "Sun Front"  },
  { XKB_KEY_L10,         "",     0, 0,0,0, CUT,      "Sun Cut"    },
  { XKB_KEY_Left,        "",     0, 0,0,1, CCLE,     "Alt+Left"   },
  { XKB_KEY_Delete,      "\177", 1, 1,1,0, CENTF,    "Ctrl+Shift+Delete" },
  { XKB_KEY_BackSpace,   "\010", 1, 0,1,0, CtrlH,    "Shift+BackSpace" }
 };
 int n = (int)(sizeof t / sizeof t[0]), i, fails = 0;

 for (i = 0; i < n; i++)
 {
  int got = keysym_to_xwpe(t[i].sym, t[i].u8, t[i].len,
                           t[i].ctrl, t[i].shift, t[i].alt, 0);
  int ok = (got == t[i].want);
  if (!ok) fails++;
  fprintf(stderr, "  %-12s want=%d got=%d %s\n",
          t[i].name, t[i].want, got, ok ? "OK" : "FAIL");
 }

 /* Chords: the physical key's Latin letter (chord_cp) and the modifiers give
    the chord key owner's code, whatever character the layout typed. */
 {
  static const struct {
   int cp, ctrl, shift, alt, want; const char *name;
  } ch[] = {
   { 's', 1,0,0, CtrlS,                "Ctrl+S"           },
   { 'p', 1,1,0, CtrlP,                "Ctrl+Shift+P is Ctrl+P" },
   { 'h', 1,0,0, CtrlH,                "Ctrl+H is Backspace" },
   { 's', 0,1,1, WPE_ALT_SHIFT_FIRST + 'S' - 'A', "Alt+Shift+S"      },
   { 'x', 0,0,1, AltX,                 "Alt+X"            },
   { '\\', 1,0,0, WPE_CTRL_BACKSLASH,  "Ctrl+\\ is not Shift+Tab" }
  };
  int m = (int)(sizeof ch / sizeof ch[0]), k;

  for (k = 0; k < m; k++)
  {
   /* The decoder returns the distinct codes (Ctrl+Shift+P, Ctrl+H); the
      editor folds them once where it takes a key, so the rows compare the
      folded code, as the editor reads it. */
   int got = wpe_binding_fold(keysym_to_xwpe(WL_NO_KEYSYM, "", 0, ch[k].ctrl,
                                             ch[k].shift, ch[k].alt, ch[k].cp),
                              WPE_STYLE_BORLAND, WPE_CTX_EDIT);
   int ok = (got == ch[k].want);
   if (!ok) fails++;
   fprintf(stderr, "  %-22s want=%d got=%d %s\n",
           ch[k].name, ch[k].want, got, ok ? "OK" : "FAIL");
  }
 }

 /* Typed multibyte characters: the codepoint must come back as text, which
    its number says (wpe_code_is_text), even when it once equalled an xwpe key
    code by value (U+0130 was 304, Alt-N; U+044F was 1103, Ctrl-Shift-D).  A
    key code is in the key space.  This is the Wayland peer of the
    ncurses/X11 typing tests, which the GUI harness cannot reach: xdotool's
    remapped Unicode keysyms do not survive weston's own xkb keymap (they
    arrive as sym 0 / u8len 0). */
 {
  static const struct { const char *u8; int len, want; const char *name; } cc[] = {
   { "\xc4\x81",     2, 0x0101, "a-macron U+0101"       },
   { "\xc4\xb0",     2, 0x0130, "I-dot U+0130 (=Alt-N)" },
   { "\xd0\xb4",     2, 0x0434, "Cyrillic-de U+0434"    },
   { "\xd1\x8f",     2, 0x044F, "Cyrillic-ya U+044F"    },
   { "\xd1\xa9",     2, 0x0469, "Cyrillic-yat U+0469"   },
   { "\xdf\x92",     2, 0x07D2, "Nko U+07D2 (=resize)"  },
   { "\xe6\x97\xa5", 3, 0x65E5, "CJK U+65E5"            }
  };
  int m = (int)(sizeof cc / sizeof cc[0]), k;
  int got;

  for (k = 0; k < m; k++)
  {
   got = keysym_to_xwpe(0, cc[k].u8, cc[k].len, 0, 0, 0, 0);
   int ok = (got == cc[k].want && wpe_code_is_text(got));
   if (!ok) fails++;
   fprintf(stderr, "  %-22s want=%d/text got=%d %s\n",
           cc[k].name, cc[k].want, got, ok ? "OK" : "FAIL");
  }
  got = keysym_to_xwpe(XKB_KEY_n, "n", 1, 0, 0, 1, 0);   /* Alt+n: a key code */
  {
   int ok = wpe_code_is_key(got);
   if (!ok) fails++;
   fprintf(stderr, "  %-22s got=%d %s\n",
           "Alt+n is not a char", wpe_key_number(got), ok ? "OK" : "FAIL");
  }
 }

 fprintf(stderr, "keysym_to_xwpe selftest: %d %s\n",
         fails, fails ? "FAILURES" : "passed (all)");
 _exit(fails ? 4 : 0);
}

/* WpeWaylandInit - entry point from we_unix.c.  Returns 0 once the native
   surface drives the editor, non-zero to fall back to X11/XWayland.
   During bring-up the native editor path is gated behind XWPE_WL_NATIVE and
   the rest falls back, so `xwpe` opens a window unless XWPE_BACKEND=wayland
   was forced, which refuses the start instead of falling back. */
int WpeWaylandInit(int *argc, char **argv)
{
 const char *selftest;
 int cw, ch, cols, rows;

 (void)argc;
 (void)argv;

 if (getenv("XWPE_WL_KEYTEST"))
  wl_keytest();                   /* does not return; no compositor needed */

 selftest = getenv("XWPE_WL_SELFTEST");
 if (selftest && *selftest)
  wl_selftest(selftest);          /* does not return */

 g_wl_uidump = getenv("XWPE_WL_UIDUMP");
 g_wl_mousetest = getenv("XWPE_WL_MOUSETEST");
 g_wl_dump_path = getenv("XWPE_WL_DUMP");   /* e_w_refresh mirrors each frame here */
 {
  const char *after = getenv("XWPE_WL_UIDUMP_AFTER");
  g_wl_dump_after = (after && *after) ? atoi(after) : 0;
 }

 if (wl_connect_and_bind() != 0)
 {
  WPE_TRACE("wayland", "no usable compositor; falling back to X11\n");
  return 1;
 }

 /* Size the window to a cell grid (probe the font before the buffer exists). */
 wpe_render_wayland_probe_cell(&cw, &ch);
 /* Initial window size: an 80x30 cell grid by default, or an explicit pixel
    size via XWPE_WL_WIDTH/XWPE_WL_HEIGHT (lets a test match another backend's
    geometry so dialog-position assertions line up). */
 {
  const char *ew = getenv("XWPE_WL_WIDTH");
  const char *eh = getenv("XWPE_WL_HEIGHT");
  int own_w = (ew && *ew) ? atoi(ew) : 80 * cw;
  int own_h = (eh && *eh) ? atoi(eh) : 30 * ch;
  if (own_w < cw * 8) own_w = cw * 8;
  if (own_h < ch * 4) own_h = ch * 4;
  wpe_wlframe_init(own_w, own_h, cw, ch);
 }

 wl_create_window();
 if (wl_show_first_frame() != 0 || wpe_render_wayland_init() != 0)
 {
  WPE_TRACE("wayland", "surface/renderer bring-up failed; falling back to X11\n");
  wl_teardown();
  return 1;
 }

 /* Grid from the actual surface size and the now-known cell metrics. */
 if (WpeRender.font_width > 0 && WpeRender.font_height > 0)
  wpe_wlframe_set_cell(WpeRender.font_width, WpeRender.font_height);
 wpe_wlframe_set_repaint(e_w_repaint_frame);
 wpe_wlframe_grid(&cols, &rows);
 e_w_note_grid_clamp(cols, rows);
 if (e_screen_start(cols, rows) != 0)
 {
  WPE_TRACE("wayland", "no memory for a screen; falling back to X11\n");
  wl_teardown();
  return 1;
 }
 if (MAXSCOL != cols || MAXSLNS != rows)
  wpe_wlframe_keep_grid(MAXSCOL, MAXSLNS);
 e_w_screen_reset();
 wpe_wlframe_paint_remainder();

 /* Publish the backend.  Reuse the audited schirm-only X functions; override
    the I/O (refresh/getch/kbhit/mouse/display/resize) with the Wayland ones.
    Mirrors WpeXtermInit's table -- the values it shares with us are unchanged. */
 e_s_u_clr         = e_s_x_clr;
 e_n_u_clr         = e_n_x_clr;
 e_frb_u_menue     = e_frb_x_menue;
 e_pr_u_col_kasten = e_pr_x_col_kasten;
 fk_u_cursor       = fk_x_cursor;
 fk_u_cursor_shown = fk_x_cursor_shown;
 fk_u_locate       = fk_x_locate;
 e_u_refresh       = e_w_refresh;
 e_u_getch         = e_w_getch;
 u_bioskey         = x_bioskey;
 e_u_sys_ini       = e_x_sys_ini;
 e_u_sys_end       = e_x_sys_end;
 e_u_system        = e_x_system;
 fk_u_putchar      = fk_x_putchar;
 fk_mouse          = fk_w_mouse;
 fk_u_grab_pointer = fk_w_grab_pointer;
 fk_u_hold_wait    = fk_w_hold_wait;  fk_u_hold_let_go = fk_w_hold_let_go;
 e_u_key_take      = e_w_key_take;
 e_u_take_resize   = e_w_take_noted_resize;
 e_u_type_ahead_drop = e_w_type_ahead_drop;
 e_u_type_ahead_settle = e_w_type_ahead_settle;
 e_u_typed_take = e_w_typed_take;
 e_u_typed_look = e_w_typed_take;
 e_u_key_hold = e_w_key_hold;
 e_u_palette_rgb   = wpe_render_wayland_palette_rgb;
 e_u_key_facts     = e_w_key_facts;
 e_u_serve_display = e_w_serve_display;
 e_u_repaint_resized = e_w_repaint_resized;
 e_u_focus_editor  = e_w_focus_editor;
 e_u_raise_editor  = e_w_raise_editor;
 e_u_screen_reset = e_w_screen_reset;
 e_u_setlastpic    = e_setlastpic;
 WpeMouseChangeShape  = (void (*)(WpeMouseShape))WpeNullFunction;
 /* The restore hook takes nothing, as WpeNullFunction does: the cast that
    used to stand here hid that mismatch from the compiler. */
 WpeMouseRestoreShape = WpeNullFunction;
 WpeDisplayEnd     = e_w_display_end;
 WpeDisplayReleaseFromHandler = WpeNullFunction;   /* no terminal of the editor's to give back */
 g_wl_conn_armed = 1;   /* from here a broken connection ends the editor, saving first */
 if (wpe_wlsock_start(WpeWl.display) != 0)
  wpe_ui_trace("wl reader none");   /* the main thread is then the only reader */
 e_u_switch_screen = WpeZeroFunction;
 e_u_d_switch_out  = (int (*)(int))WpeZeroFunction;
 e_u_deb_out       = e_t_deb_out;
 if (WpeWl.ddm && WpeWl.ddev)     /* OS clipboard via wl_data_device */
 {
  e_clip_os_set = e_clip_w_set;   /* ^C / ^Ins -> the Wayland selection */
  e_clip_os_get = e_clip_w_get;   /* ^V <- another app's selection      */
 }

 MCI = 7;   /* scrollbar track  (ACS via draw_acs, as X11) */
 MCA = 11;  /* scrollbar thumb */
 RD1 = 1; RD2 = 2; RD3 = 3; RD4 = 4; RD5 = 5; RD6 = 6;
 RE1 = 1; RE2 = 2; RE3 = 3; RE4 = 4; RE5 = 5; RE6 = 6;
 WBT = 1;

 WPE_TRACE("wayland", "native backend up: %dx%d, %dx%d cells\n",
           WpeWl.width, WpeWl.height, MAXSCOL, MAXSLNS);
 return 0;
}

#endif /* HAVE_WAYLAND */
