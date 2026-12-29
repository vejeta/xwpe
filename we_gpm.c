#ifdef HAVE_LIBGPM
/* we_gpm.c -- GPM routines for xwpe.
   Copyright (C) 1998 Sebastiano Suraci
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This is free software; see the file COPYING (GPL-2).
   Based on we_linux.c -- Created by Sebastiano Suraci */

#include "edit.h"
#include "we_fdloop.h"
#include <gpm.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#define WPE_PLATFORM_WANTS_CONSOLE_IOCTLS   /* KDGETMODE, VT_GETSTATE */
#include "we_platform.h"

/* GPM packs the three mouse buttons into the low bits of ep->buttons
   (4=left, 2=middle, 1=right); this masks "any button down". */
#define GPM_BUTTON_MASK 7

/* How long one mouse-state poll waits for the console to deliver.  Menus and
   dialog loops poll once per iteration, so this bound is what keeps the
   keyboard alive when the console has nothing to say; it is the same order as
   the loop's own sleep when the keyboard cannot be watched (WPE_FD_POLL_MS,
   we_fdloop.h).  A real
   console answers at once, so a drag there is not slowed by it. */
#define GPM_POLL_MS 50

int WpeGpmHandler(Gpm_Event *ep, void *data);

/**
 * WpeGpmTtyIsConsole - Whether one descriptor is a terminal GPM can serve.
 * @fd: the descriptor to classify.
 *
 * GPM serves the physical screen.  A pseudo-terminal -- ssh, tmux, screen, any
 * terminal emulator -- gets its mouse from the terminal's own reports, and
 * asking GPM there waits for an event that can never arrive.  The kernel is
 * asked first because it cannot be wrong the way TERM is: a virtual console
 * answers the VT ioctls and a pty fails them with ENOTTY.
 *
 * The fallback excludes pseudo-terminals only, and both ends of one: the slave
 * is /dev/pts/N and the master is /dev/ptmx.  Any other tty -- a serial
 * console, for one -- is left exactly as it was, because gpm may well be what
 * serves it and this test has no business taking a working mouse away.
 * Return: 1 when the console path applies to @fd, else 0.
 */
static int WpeGpmTtyIsConsole(int fd)
{
#if WPE_HAS_LINUX_CONSOLE
 int mode = 0;
 struct vt_stat vts;
#endif
 const char *name;

 if (fd < 0 || !isatty(fd))
  return(0);
#if WPE_HAS_LINUX_CONSOLE
 if (ioctl(fd, KDGETMODE, &mode) == 0)
  return(1);
 memset(&vts, 0, sizeof vts);
 if (ioctl(fd, VT_GETSTATE, &vts) == 0)
  return(1);
#endif
 name = ttyname(fd);
 if (!name)
  return(0);
 if (strcmp(name, "/dev/ptmx") == 0)
  return(0);
 return (strncmp(name, "/dev/pts/", 9) != 0);
}

/**
 * WpeGpmIsConsoleTty - Whether this session sits on a terminal GPM serves.
 *
 * The editor's keys come from stdin when stdin is a terminal and from the
 * controlling terminal when it is not -- that is what curses does -- so a
 * console session started with its input redirected (`wpe < notes`) is still a
 * console session and must not lose the mouse it was proved to have.  A stdin
 * that IS a terminal decides on its own: a pty there means a pty, and opening
 * /dev/tty would only find the same one.
 * Return: 1 when the console path applies, else 0.
 */
static int WpeGpmIsConsoleTty(void)
{
 int fd, ret;

 if (WpeGpmTtyIsConsole(STDIN_FILENO))
  return(1);
 if (isatty(STDIN_FILENO))
  return(0);
 fd = open("/dev/tty", O_RDONLY | O_NOCTTY);
 if (fd < 0)
  return(0);
 ret = WpeGpmTtyIsConsole(fd);
 close(fd);
 return(ret);
}

int WpeGpmMouseInit(void)
{
 Gpm_Connect c;
 int ret;

 /* Check if gpm daemon is accessible before trying to connect.
    Without this check, libgpm tries to launch /usr/sbin/gpm
    which prints "not found" if gpm is not installed. */
 if (access("/dev/gpmctl", F_OK) != 0 && access("/var/run/gpm.pid", F_OK) != 0)
  return(-1);

 /* A daemon on this machine says nothing about THIS terminal: gpm serves the
    console, so a pty keeps the terminal's own mouse reports even while the
    daemon runs.  Without this test every ssh, tmux and screen session on such
    a box took the console path, and its menus stopped reading keys while
    waiting for a console event (SC-dialog-engine-45).  Gpm_Open below refuses
    only xterm-like TERM values, which is why xterm escaped this by accident
    while screen and tmux did not. */
 if (!WpeGpmIsConsoleTty())
  return(-1);

 Gpm_GetServerVersion(NULL);
 gpm_zerobased = 1;
 c.eventMask = ~0;
 c.defaultMask = ~GPM_HARD;
 c.minMod = 0;
 c.maxMod = ~0;
 ret = Gpm_Open(&c, 0);
 if (ret == -2)
 {
  /* Xterms returns mouse information through stdin which xwpe currently
    doesn't support */
  Gpm_Close();
  return(-1);
 }
 if (ret == -1)
 {
  return(-1);
 }
 gpm_handler = WpeGpmHandler;
 return(0);
}

/**
 * WpeGpmModifiers - The modifiers GPM says were held, as the editor names them.
 * @modifiers: the event's keyboard shift state (the kernel's: Shift 1, Ctrl 4,
 * Alt 8).
 * Return: E_MOUSE_MOD_* bits, as the other displays publish them in e_mouse.k.
 */
static int WpeGpmModifiers(int modifiers)
{
 int mods = 0;

 if (modifiers & 1) mods |= E_MOUSE_MOD_SHIFT;
 if (modifiers & 4) mods |= E_MOUSE_MOD_CTRL;
 if (modifiers & 8) mods |= E_MOUSE_MOD_ALT;
 return(mods);
}

/**
 * WpeGpmButtonsToXwpe - Put GPM's button bits in the editor's own order.
 *
 * GPM numbers the buttons right-to-left (GPM_B_LEFT is 4, GPM_B_RIGHT is 1);
 * the editor's input layer and the dialog engine read e_mouse.b the other way
 * round (left = 1, middle = 2, right = 4), the order the ncurses reader uses,
 * so a console user's left click is a left click in a dialog too.
 */
static int WpeGpmButtonsToXwpe(int buttons)
{
 int k = 0;

 if (buttons & GPM_B_LEFT)   k |= 1;
 if (buttons & GPM_B_MIDDLE) k |= 2;
 if (buttons & GPM_B_RIGHT)  k |= 4;
 return(k);
}

/* The buttons that are down by the events read so far, in GPM's bits. */
static int s_gpm_held = 0;

/**
 * WpeGpmHeldAfter - The buttons that are down after an event.
 * @ep: the event; @held: the buttons that were down before it.
 *
 * A release names the buttons that come up, every other event those that are
 * down.
 * Return: GPM's button bits.
 */
static int WpeGpmHeldAfter(const Gpm_Event *ep, int held)
{
 int named = ep->buttons & GPM_BUTTON_MASK;

 if (!(ep->type & GPM_UP))
  return((ep->type & GPM_DOWN) ? held | named : named);
 return(named ? held & ~named : 0);
}

/**
 * WpeGpmPressed - The button an event pressed.
 * @ep: the event; @held: the buttons that were down before it.
 *
 * What the user gets: each button of the console's mouse does what it does on
 * X11, once for each press; a move and a release press nothing.
 * Return: 1 left, 2 middle, 4 right, 0 for none.
 */
static int WpeGpmPressed(const Gpm_Event *ep, int held)
{
 int named = ep->buttons & GPM_BUTTON_MASK;
 int pressed;

 if (!(ep->type & GPM_DOWN))
  return(0);
 pressed = WpeGpmButtonsToXwpe((named & ~held) ? named & ~held : named);
 return(pressed & -pressed);
}

/**
 * WpeGpmHandler - Take one event of the console's mouse.
 * @ep: the event; @data: unused.
 *
 * Draws the pointer and fills e_mouse.
 * Return: a press as its negative button mask (-1 left, -2 middle, -4 right),
 * as X11's reader gives it, else 0.
 */
int WpeGpmHandler(Gpm_Event *ep, void *data)
{
 extern struct mouse e_mouse;
 int pressed = WpeGpmPressed(ep, s_gpm_held);

 (void) data;
 GPM_DRAWPOINTER(ep);
 s_gpm_held = WpeGpmHeldAfter(ep, s_gpm_held);
 if (ep->buttons & GPM_BUTTON_MASK)
 {
  e_mouse.x = ep->x;
  e_mouse.y = ep->y;
  e_mouse.k = WpeGpmModifiers(ep->modifiers);
 }
 e_mouse.b = WpeGpmButtonsToXwpe(s_gpm_held);
 return(-pressed);
}

/* The button of a press WpeGpmReadable took (1 left, 2 middle, 4 right), for
   the terminal's reader to give as a key (e_mouse is already filled); else 0. */
int g_gpm_click_pending = 0;

/* The last state the console reported, written by WpeGpmReadable (the loop's
   callback for the descriptor) and read by WpeGpmMouse; and how many events
   were read so far, which a hold's wait compares before and after. */
static Gpm_Event s_gpm_last;
static int s_gpm_have_last = 0;
static unsigned long s_gpm_events = 0;
/* The keyboard's descriptor, which a hold mutes in the loop, and what it
   was watched for before. */
static const int s_gpm_kbd_fd = STDIN_FILENO;
static int s_gpm_kbd_events = -1;

/**
 * WpeGpmKeyWaiting - Has the user typed a key during the hold?
 *
 * The keyboard's descriptor is muted in the loop for the hold, so the wait
 * is not woken by a key: the terminal reader is asked, which knows what it
 * read ahead with a paste.  The key is not taken, it waits for the reader
 * after the hold.
 * Return: non-zero when a key waits.
 */
static int WpeGpmKeyWaiting(void)
{
 return(WpeTermKeyWaiting());
}

/* The gpm connection fd, for the terminal input loop to poll(). <0 when GPM
   is not connected (e.g. inside a terminal emulator), so the caller skips it. */
int WpeGpmFd(void)
{
 return gpm_fd;
}

/* What Gpm_GetEvent answers when the mouse server (gpmd) ended the
   connection: libgpm has then closed the descriptor.  A read that failed
   for another reason answers -1 and is tried again. */
#define GPM_CONNECTION_ENDED 0

/* wpe_fd_poll callback: drain one GPM event when gpm_fd is readable, run our
   handler (draws the pointer via GPM_DRAWPOINTER and fills e_mouse), and keep
   the button of a press for the input loop.  This is the missing pump: without it the
   GPM pointer never moves and clicks never register on the bare console.
   When gpmd ends the connection the descriptor leaves the loop here: it is
   closed, and watching it on would call this for ever or watch whatever the
   process opens next under the same number. */
void WpeGpmReadable(int fd, void *data)
{
 Gpm_Event ev;
 int got;

 (void) data;
 got = Gpm_GetEvent(&ev);
 if (got == GPM_CONNECTION_ENDED)
 {
  wpe_fd_del(fd);
  return;
 }
 if (got > 0)
 {
  int press = WpeGpmHandler(&ev, NULL);

  s_gpm_last = ev;
  s_gpm_last.buttons = s_gpm_held;
  s_gpm_have_last = 1;
  s_gpm_events++;
  if (press != 0)
   g_gpm_click_pending = -press;
 }
}

/**
 * WpeGpmMouse - The console's mouse state, without a wait.
 * @g: the drag-poll result: g[1] the button mask, g[2]/g[3] the position in
 *     eighths of a cell, exactly as the terminal backend publishes it.
 *
 * One snapshot per call, never one per turn of a loop: a console that cannot
 * answer makes libgpm report through syslog on every attempt, and no time
 * bound can cover a send() that blocks inside that report, so capping the
 * attempts is what caps the rate.  The event the editor's loop read (the
 * descriptor is watched there, WpeGpmReadable) is the fallback when the
 * console cannot answer: running out of time is NOT a button release, and
 * repeating the last state is what keeps a drag on the bare console going
 * until gpm says the button came up.  With nothing ever reported there is no
 * button held and the position is the one the editor already has, so the
 * pointer does not jump to the corner.  The wait for the next event is the
 * hold's (WpeGpmHoldWait), in the editor's loop.
 * Return: 1, as before.
 */
int WpeGpmMouse(int *g)
{
 extern struct mouse e_mouse;
 Gpm_Event e;

 memset(&e, 0, sizeof e);
 if (Gpm_GetSnapshot(&e) > 0)
 {
  s_gpm_last = e;
  s_gpm_have_last = 1;
 }
 else if (!s_gpm_have_last)
 {
  g[1] = g[0] = 0;
  g[2] = e_mouse.x * 8;
  g[3] = e_mouse.y * 8;
  return(1);
 }
 else
  e = s_gpm_last;

 g[1] = g[0] = WpeGpmButtonsToXwpe(e.buttons);
 g[2] = e.x * 8;
 g[3] = e.y * 8;
 return(1);
}

/**
 * WpeGpmHoldWait - Wait for the pointer while a button is held (console).
 * @bound_ms: the longest wait, or -1.
 *
 * What the user gets: a button held on the bare console never stops the
 * editor serving its loop, so the end request, a child's end and the
 * debugger's stream are served while it is down.  The descriptor is watched
 * by the loop with WpeGpmReadable as its callback, which stores the event;
 * the console may report nothing, so the wait is bounded by GPM_POLL_MS.  A
 * key typed ends the hold without being read (the click chooses nothing)
 * and the release that follows is no key (WpeGpmPressed).
 * Return: E_HOLD_WAKE_POINTER when the console reported during the wait,
 * E_HOLD_WAKE_LAID_OUT when the desk was laid out, E_HOLD_WAKE_KEY when a
 * key was typed, else E_HOLD_WAKE_NOTHING.
 */
EHoldWake WpeGpmHoldWait(int bound_ms)
{
 unsigned long before = s_gpm_events;

 if (bound_ms < 0 || bound_ms > GPM_POLL_MS)
  bound_ms = GPM_POLL_MS;
 if (WpeTermHoldWalkRan())
  return(E_HOLD_WAKE_LAID_OUT);
 if (WpeGpmKeyWaiting())
  return(E_HOLD_WAKE_KEY);
 e_fd_hold_wait(WpeTermGpmWatched(), bound_ms);
 if (WpeTermHoldWalkRan())
  return(E_HOLD_WAKE_LAID_OUT);
 /* The keyboard and the console are two descriptors and gpm stamps no time
    on a report, so a key and a release that arrive in one wake cannot be
    put in order.  The key wins, which chooses nothing: the wrong answer to
    a release that came first is a row not run, never a row run by mistake.
    A key that was already waiting when the wait began is caught above. */
 if (WpeGpmKeyWaiting())
  return(E_HOLD_WAKE_KEY);
 if (s_gpm_events != before)
  return(E_HOLD_WAKE_POINTER);
 return(E_HOLD_WAKE_NOTHING);
}

/**
 * WpeGpmGrabPointer - A hold of a button begins (@on) or ends (console).
 * @on: non-zero at the begin, 0 at the end.
 *
 * At the begin the keyboard's descriptor is muted in the loop: with the
 * mouse out of band, a key typed during the hold would make stdin readable
 * with nobody reading it, and every wait would return at once.  The keys
 * wait for the main reader, as on X11.  At the end the keyboard is watched
 * again, and a press or a motion that came during the hold is not given to
 * the key reader after it.
 * Return: 0.
 */
int WpeGpmGrabPointer(int on)
{
 if (on)
 {
  s_gpm_kbd_events = wpe_fd_mute(s_gpm_kbd_fd);
  return(0);
 }
 wpe_fd_unmute(s_gpm_kbd_fd, s_gpm_kbd_events);
 s_gpm_kbd_events = -1;
 g_gpm_click_pending = 0;
 return(0);
}

#endif

