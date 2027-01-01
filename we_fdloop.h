#ifndef __WE_FDLOOP_H
#define __WE_FDLOOP_H
/*-------------------------------------------------------------------------*\
  <we_fdloop.h> -- File descriptor event loop for xwpe

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  Multiplexes multiple fd sources (X11 display, gdb pipes, pty master)
  via poll().  Each fd has a callback that fires when data is available.
  Follows GDB's event-loop.c pattern adapted to Kruse's architecture.

  Timers live in the same loop, as in GLib's main loop and libuv: the
  nearest due timer bounds the poll() timeout, and due timers run after
  the fds.  Only poll() and the monotonic clock are used, so a waiting
  line or a deadline ticks the same on every POSIX system.

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING.
\*-------------------------------------------------------------------------*/

#include <stddef.h>
#include <stdint.h>

typedef void (*wpe_fd_callback)(int fd, void *data);
typedef void (*wpe_timer_callback)(void *data);

/* Poll cadence (ms) for the debugger/run event loops: short enough to stay
   responsive to the keyboard, long enough not to spin.  (-1 = block.) */
#define WPE_FD_POLL_MS 50

/* Unit conversions for callers whose intervals are kept in other units. */
#define WPE_TIMER_MS_PER_S  1000L
#define WPE_TIMER_NS_PER_MS 1000000L
/* No timer: what a caller keeps in place of an id it has not been given. */
#define WPE_TIMER_NONE 0

int  wpe_fd_add(int fd, int events, wpe_fd_callback cb, void *data);
void wpe_fd_del(int fd);
int  wpe_fd_mute(int fd);
void wpe_fd_unmute(int fd, int events);
void wpe_fd_release(int fd);
void wpe_fd_dispatch(int fd);
int  wpe_fd_poll(int timeout_ms);
int  wpe_fd_poll_held(int bound_ms);
int64_t wpe_clock_ms(void);
/* The most milliseconds that can have passed since wpe_clock_ms read @from_ms, for a moment that must not be dated too
   late: both readings are cut to whole ones, so their difference can be almost one short. */
static inline long wpe_clock_since_at_most(int64_t from_ms)
{
 return (long)(wpe_clock_ms() - from_ms) + 1;
}
/* For a descriptor's callback: what it reads now was written no earlier than this moment of wpe_clock_ms, as far as the
   loop can tell.  What came while a question kept the descriptor waiting is dated from that question's end.  0 outside
   a callback. */
int64_t wpe_fd_quiet_ms(void);
void wpe_fd_refusal(const char *what, int fd, char *line, size_t sz);
int  wpe_timer_add(long interval_ms, int repeat, wpe_timer_callback cb, void *data);
void wpe_timer_del(int id);

/* What runs before and after every callback the loop serves, a descriptor's
   or a timer's: the screen's owner notes that a callback is running and,
   when the outermost one has returned, shows what it asked to draw.  One
   place for all of them, so no registration can escape it. */
typedef void (*wpe_loop_hook)(void);
void wpe_loop_hooks_set(wpe_loop_hook before, wpe_loop_hook after);

/* What runs before and after the loop's own work that is not a callback:
   the writes it finishes and the stalls it says (wpe_fd_flush_ready,
   wpe_fd_writers_say_due).  What that work says on the status row is
   content like a callback's, so the screen's owner is told it is running. */
void wpe_loop_work_hooks_set(wpe_loop_hook begins, wpe_loop_hook ends);

/* What wpe_fd_readable_now says about a descriptor. */
#define WPE_FD_NOT_READABLE 0
#define WPE_FD_READABLE     1
#define WPE_FD_INVALID      (-1)
int  wpe_fd_readable_now(int fd);

/* How wpe_fd_read_line ended. */
#define WPE_FD_LINE_WHOLE     0   /* the delimiter came */
#define WPE_FD_LINE_CUT       1   /* n - 1 bytes came and the line goes on */
#define WPE_FD_LINE_EOF       2   /* the writer closed before a delimiter */
#define WPE_FD_LINE_DEADLINE  3   /* the deadline came before a delimiter */
#define WPE_FD_LINE_ERROR   (-1)  /* poll or read failed, or bad arguments */
int  wpe_fd_read_line(int fd, char *out, size_t n, int delim,
                      long deadline_ms, size_t *taken);

/* wpe_fd_wait_for: no deadline; and how it ended. */
#define WPE_WAIT_FOREVER (-1L)
#define WPE_WAIT_TIMEOUT 0
#define WPE_WAIT_DONE    1
#define WPE_WAIT_INPUT   2   /* a key or display event for the caller's reader */
typedef int (*wpe_wait_pred)(void);
int  wpe_fd_wait_for(wpe_wait_pred pred, long deadline_ms, const char *what);
const char *wpe_fd_waiting_for(void);
int  wpe_fd_wait_serving(wpe_wait_pred pred, const char *what, int quiet_fd,
                         void (*serve)(void), long deadline_ms);
/* At the editor's end only: run the loop, the keyboard and displays no
   longer read, until @pred or the deadline. */
int  wpe_fd_end_wait(wpe_wait_pred pred, long deadline_ms);

/* Bytes for a child: queued per descriptor and written by the loop when the
   descriptor is writable, in order and whole, so a child that stops reading
   never freezes the editor.  A message is taken whole or refused whole.
   With nothing waiting one message of any size is taken (the language
   server is sent the whole file on every completed line: 1 MB for the
   largest source here), so a server that lags by one message is never
   ended; behind it the queue takes no more than WPE_FD_WRITE_QUEUE_MAX.
   Memory: one descriptor holds at most the larger of 4 MiB and its largest
   single message, which its sender has just built in memory itself, so the
   copy at most doubles that peak.  Only the language server, the build
   server, an adapter and the clipboard (the Wayland copy served to a
   pasting application: each unread paste holds a full copy of the
   copied text) send messages that size: a debugger's commands
   are under a kilobyte and typed keys a few bytes each, so the editor
   holds about 12 MiB at worst (32 x 4 MiB = 128 MiB is the bound no
   session reaches).  65536 would end a language server on a 100 KB file
   as soon as one line's update waited behind another. */
#define WPE_FD_WRITE_QUEUE_MAX   (4L * 1024L * 1024L)
#define WPE_FD_WRITE_STALL_MS    5000L   /* no byte taken for this long: the user is told */
#define WPE_FD_WRITE_SENT        0
#define WPE_FD_WRITE_QUEUED      1       /* some or all bytes wait for the child to read */
#define WPE_FD_WRITE_REFUSED    (-1)     /* queue full, the descriptor closed, or it blocks */
#define WPE_FD_WRITE_CLOSED     (-2)     /* EPIPE: the child's end is gone */

int  wpe_fd_write(int fd, const void *buf, size_t n, const char *what,
                  const char *ends);
int  wpe_fd_write_flush(int fd);   /* the result is the caller's: nobody is told */
long wpe_fd_write_pending(int fd);
int  wpe_fd_close(int fd);   /* the one way a child's input is closed */
int  wpe_fd_close_when_written(int fd);   /* ... once its queue is out */
int  wpe_fd_close_when_written_within(int fd, long idle_ms);   /* ... or the reader is silent that long */
int  wpe_fd_write_stalled(int fd);
void wpe_fd_write_say_set(void (*say)(const char *line));

/* A queue the loop had to drop.  @how is WPE_FD_WRITE_CLOSED (the child
   closed its input) or WPE_FD_WRITE_REFUSED (any other error, or the number
   was closed behind the loop).  Called once, from the loop, after the walk
   of the writers and before any reader is served.  @fd is still the
   owner's to close, with wpe_fd_close; when @how is WPE_FD_WRITE_REFUSED the
   number may already be closed.  The function may close descriptors,
   write, register, or start a child.  A failure at the call (wpe_fd_write
   or wpe_fd_write_flush answering REFUSED or CLOSED) is the return value's
   and is not told here.  wpe_fd_close and wpe_fd_close_when_written forget
   the owner: a descriptor handed to the loop to close has none, and
   wpe_fd_write_failed_set refuses one. */
typedef void (*wpe_fd_write_failed_fn)(int fd, int how, void *data);
int  wpe_fd_write_failed_set(int fd, wpe_fd_write_failed_fn tell, void *data);
void wpe_fd_write_failed_forget(int fd);

/* The one call the loop owes: set once, then asked for with wpe_loop_owe().
   The loop runs it once at the end of its current or next pass, at the
   top of the loop, never inside the caller, and does not sleep while it
   is owed.  wpe_loop_owed_set answers -1 when another function is set. */
typedef void (*wpe_loop_owed_fn)(void);
int  wpe_loop_owed_set(wpe_loop_owed_fn fn);
void wpe_loop_owe(void);

/* The wake a signal handler gives a wait.  A wait looks at its condition and
   then sleeps; a signal that sets the condition between the two would not
   end the sleep.  The handler calls wpe_loop_signal_wake() after it sets the
   condition, and every wpe_fd_poll watches the pipe that call writes (not wpe_fd_poll_held with nothing registered, nor a line read's own wait).
   wpe_loop_signal_open() makes the pipe, once, before the handler is
   installed (0, or -1 when no pipe could be made: the window stays then).
   wpe_loop_signal_fd() is the read end, for a sleep outside the loop that
   must end at once on the same signal, or a negative number without a pipe. */
int  wpe_loop_signal_open(void);
void wpe_loop_signal_wake(void);
int  wpe_loop_signal_fd(void);

/* The editor's side (we_hfkt.c): watch an fd and say so on the bottom row
   when the loop cannot; wait for a key whether or not the keyboard is
   watched.  Every callback consumes what made its fd ready, or stops
   watching it: one that returns early and leaves the data there makes the
   loop spin (see e_fd_watch). */
int  e_fd_watch(int fd, int events, wpe_fd_callback cb, void *data, const char *what);
void e_fd_key_wait(int keyboard_watched);
void e_fd_hold_wait(int watched, int bound_ms);

#endif
