/* we_fdloop.c                                            */
/* Copyright (C) 2026 Juan Manuel Mendez Rey               */
/* This is free software; you can redistribute it and/or   */
/* modify it under the terms of the                        */
/* GNU General Public License, see the file COPYING.       */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "we_child.h"
#include "we_fdloop.h"

/* Descriptors watched at once.  Counted for the most the editor holds at
   once: the keyboard, the display, the end pipe (we_unix.c) and the
   children's wake pipe (we_child.c), four; a debug session's transport and
   its program's pty, two; four adapters Quit is still ending, each with its
   transport and pty, eight; the language server, the build, the assistant's
   reply and its host, four; the console mouse and the clipboard pipe, two.
   That is twenty; twice sixteen leaves room for what is added later. */
#define WPE_FD_EDITORS 32
/* And the output of each job a command of the assistant left running
   (ai_capture_leave_to_jobs), so servers left in the background never take
   the place of a build, a debugger or the assistant's reply. */
#define WPE_FD_MAX (WPE_FD_EDITORS + WPE_CHILD_REST_MAX)
/* Timers live at once: a debugger start, a build, the assistant's spinner and
   the agent host's deadline, with room to spare. */
#define WPE_TIMER_MAX 16
/* poll()'s "no bound": wait until an fd wakes. */
#define WPE_POLL_FOREVER (-1)
/* poll()'s "do not sleep": answer with what is ready now. */
#define WPE_POLL_NOW 0

typedef struct {
 int id;                 /* WPE_TIMER_NONE while the slot is free         */
 int64_t due_ms;         /* monotonic time it is due at                   */
 long interval_ms;
 int repeat;
 int in_pass;            /* was live when the current firing pass began   */
 wpe_timer_callback callback;
 void *data;
} wpe_timer_entry;

static wpe_timer_entry timer_table[WPE_TIMER_MAX];
static int timer_last_id = WPE_TIMER_NONE;

/* The events a ready fd is served for: data, urgent data, a hang-up or an
   error (the callback reads the EOF and unregisters), and POLLOUT for an fd
   that asked for it (a connect or a TLS handshake waiting to write). */
#define WPE_FD_SERVED_EVENTS (POLLIN | POLLPRI | POLLHUP | POLLERR | POLLOUT)

/* One registration.  Readiness is served the way timers fire: what poll()
   reported is kept in the entry (pending) and taken off it before the
   callback runs, as a timer's in_pass is, so a nested poll that served it
   already leaves nothing for the outer pass, and a registration made after
   the poll starts with nothing.  While its callback runs the entry is busy
   and a nested poll does not watch it, as a firing timer is re-armed before
   its callback so a nested poll cannot fire it again. */
typedef struct {
 int fd;
 int events;
 wpe_fd_callback callback;
 void *data;
 int active;
 short pending;          /* revents poll() reported, not served yet           */
 int busy;               /* its callback is running                           */
 int64_t quiet_ms;       /* what waits on it unread came no earlier           */
} wpe_fd_entry;

static wpe_fd_entry fd_table[WPE_FD_MAX];
static int fd_count = 0;
static int64_t fd_quiet_ms;     /* the quiet_ms of the descriptor whose callback runs; 0 outside one */

/* Run before and after every callback served; NULL until the screen's owner
   sets them. */
static wpe_loop_hook loop_before_callback = NULL;
static wpe_loop_hook loop_after_callback = NULL;

/**
 * wpe_loop_hooks_set - Name what runs before and after every callback.
 * @before, @after: the screen's owner's two calls, or NULL for none.
 *
 * A descriptor's callback and a timer's both pass through the two, so a
 * reply, a build's output or a spinner's tick that asks to be drawn is
 * drawn under the owner's rule whoever registered it.
 */
void wpe_loop_hooks_set(wpe_loop_hook before, wpe_loop_hook after)
{
 loop_before_callback = before;
 loop_after_callback = after;
}

/* Run before and after the loop's own work that is no callback; NULL until
   the screen's owner sets them. */
static wpe_loop_hook loop_work_begins = NULL;
static wpe_loop_hook loop_work_ends = NULL;

/**
 * wpe_loop_work_hooks_set - Name what runs around the loop's own work.
 * @begins, @ends: the screen's owner's two calls, or NULL for none.
 *
 * The loop finishes a write and says a stall (a command's input that went
 * nowhere) outside any callback.  The line it says is drawn under the
 * owner's rule like a callback's, so the owner is told when this work runs.
 */
void wpe_loop_work_hooks_set(wpe_loop_hook begins, wpe_loop_hook ends)
{
 loop_work_begins = begins;
 loop_work_ends = ends;
}

/** wpe_loop_work_begin - Tell the owner the loop's own work starts. */
static void wpe_loop_work_begin(void)
{
 if (loop_work_begins)
  loop_work_begins();
}

/** wpe_loop_work_end - Tell the owner the loop's own work is over. */
static void wpe_loop_work_end(void)
{
 if (loop_work_ends)
  loop_work_ends();
}

/** wpe_loop_before - Run the hook that opens a callback, if one is set. */
static void wpe_loop_before(void)
{
 if (loop_before_callback)
  loop_before_callback();
}

/** wpe_loop_after - Run the hook that closes a callback, if one is set. */
static void wpe_loop_after(void)
{
 if (loop_after_callback)
  loop_after_callback();
}

/* Descriptors with bytes waiting for their child to read them: at most one
   per watched descriptor, and a child's input is one of those. */
#define WPE_FD_WRITERS_MAX WPE_FD_MAX
/* The longest line the stall says: a child's name, the bytes and the way
   out. */
#define WPE_FD_WRITE_LINE_MAX 256

/* The bytes queued for one descriptor: buf[off..len) waits, in order. */
typedef struct {
 int used;
 int fd;
 char *buf;
 size_t off, len, cap;
 const char *what;       /* "gdb": names the child in the stall line          */
 const char *ends;       /* what ends it, or NULL                             */
 int64_t stall_due_ms;   /* no byte taken by then: the stall line             */
 long abandon_idle_ms;   /* handed over with a bound: no byte for this long drops it; 0 none */
 int64_t abandon_due_ms; /* when that bound runs out without a byte                  */
 int abandon_fill;       /* the bytes the pipe held when the bound last started; -1 unknown */
 int stalled;            /* the stall line was said, no byte taken since      */
 int close_when_empty;   /* the loop closes fd once the last byte is out      */
} wpe_fd_writer;

static wpe_fd_writer writer_table[WPE_FD_WRITERS_MAX];
static void (*wpe_fd_write_say_hook)(const char *line);

/* Who is told when a descriptor's queue fails on the loop.  The entry lives
   from wpe_fd_write_failed_set to wpe_fd_close.  A failure marks it
   (failed, how) during the walk of the writers and the loop tells it after
   the walk, once, taking the entry out before the call. */
typedef struct {
 int used;
 int fd;
 int failed;                    /* its queue failed; told after the walk       */
 int how;                       /* WPE_FD_WRITE_CLOSED or WPE_FD_WRITE_REFUSED */
 wpe_fd_write_failed_fn tell;
 void *data;
} wpe_fd_write_owner;

static wpe_fd_write_owner write_owner_table[WPE_FD_WRITERS_MAX];

/* The one call the loop owes (see wpe_loop_owed_set) and whether it is
   asked for now. */
static wpe_loop_owed_fn loop_owed_fn = NULL;
static int loop_owed_flag = 0;

/* Callbacks, timers and stall lines the loop has run, ever: a wait compares
   it before and after a poll to tell work done from a wake that only a
   display reads. */
static unsigned long wpe_loop_work = 0;

static wpe_fd_entry *wpe_fd_find(int fd)
{
 int i;
 for (i = 0; i < fd_count; i++)
  if (fd_table[i].active && fd_table[i].fd == fd)
   return &fd_table[i];
 return NULL;
}

/**
 * wpe_fd_free_slot - A slot no fd uses.
 *
 * A debugger, a language server or the assistant that closes an older stream
 * must not stop the editor from opening a new one once the table has been
 * full: a slot freed anywhere in the table is reused before the table grows.
 * fd_count is the high-water mark the loops walk, so it moves only when the
 * slot is taken past its end.
 * Return: the slot, or NULL when every slot is taken.
 */
static wpe_fd_entry *wpe_fd_free_slot(void)
{
 int i;

 for (i = 0; i < fd_count; i++)
  if (!fd_table[i].active)
   return &fd_table[i];
 if (fd_count < WPE_FD_MAX)
  return &fd_table[fd_count];
 return NULL;
}

/**
 * wpe_fd_add - Watch @fd, or change what an fd already watched waits for.
 * @fd: the descriptor; @events: the poll() events; @cb: what runs when it
 * wakes, or NULL for an fd that only wakes the loop (the keyboard).
 *
 * A new registration starts with no readiness: an fd opened by a callback
 * and given the number of one it just closed is not served by what poll()
 * said about the old one, so its reader never blocks on data that is not
 * there.
 * Return: 0, or -1 when @fd is negative or every slot is taken (the caller
 * then says so and ends what it started, see e_fd_watch).
 */
int wpe_fd_add(int fd, int events, wpe_fd_callback cb, void *data)
{
 wpe_fd_entry *e;

 if (fd < 0)
  return -1;
 e = wpe_fd_find(fd);
 if (e)
 {
  e->events = events;
  e->callback = cb;
  e->data = data;
  return 0;
 }
 e = wpe_fd_free_slot();
 if (!e)
  return -1;
 e->fd = fd;
 e->events = events;
 e->callback = cb;
 e->data = data;
 e->active = 1;
 e->pending = 0;
 e->busy = 0;
 e->quiet_ms = wpe_clock_ms();
 if (e == &fd_table[fd_count])
  fd_count++;
 return 0;
}

/**
 * wpe_fd_del - Stop watching @fd for input.
 * @fd: the descriptor.
 *
 * Bytes queued for it stay queued: a debug adapter's socket is read by the
 * run and then by the stop's requests, unwatched and watched again between
 * them, and a request queued meanwhile must still reach the adapter (a
 * program's pty is read and typed into the same way).  Closing is what
 * forgets the queue: wpe_fd_close.
 */
void wpe_fd_del(int fd)
{
 int i;

 for (i = 0; i < fd_count; i++)
 {
  if (fd_table[i].active && fd_table[i].fd == fd)
  {
   fd_table[i].active = 0;
   fd_table[i].pending = 0;
   while (fd_count > 0 && !fd_table[fd_count - 1].active)
    fd_count--;
   return;
  }
 }
}

/**
 * wpe_fd_mute - Stop waking for @fd, without forgetting it.
 * @fd: a descriptor the loop watches.
 *
 * For the length of a command that has the keyboard's terminal: the keys the
 * user types are the command's, and a loop that woke for them again and
 * again, with no one in the editor to read them, would spin.
 * Return: the events @fd was watched for, to give back to wpe_fd_unmute, or
 * -1 when it is not watched.
 */
int wpe_fd_mute(int fd)
{
 wpe_fd_entry *e = wpe_fd_find(fd);
 int events;

 if (!e)
  return -1;
 events = e->events;
 e->events = 0;
 e->pending = 0;
 return events;
}

/**
 * wpe_fd_unmute - Watch @fd for what it was watched for before wpe_fd_mute.
 * @fd: the descriptor; @events: what wpe_fd_mute returned (-1 is left alone).
 */
void wpe_fd_unmute(int fd, int events)
{
 wpe_fd_entry *e = wpe_fd_find(fd);

 if (e && events >= 0)
  e->events = events;
}

/**
 * wpe_fd_refusal - The line that says a stream cannot be watched.
 * @what: what the user would have seen ("the AI reply", "the build output");
 * @fd: the descriptor wpe_fd_add refused; @line, @sz: where to write it.
 *
 * Without it a reply, a build's output or a debugger's answer that the loop
 * cannot watch simply never arrives, and the user waits for it.
 */
void wpe_fd_refusal(const char *what, int fd, char *line, size_t sz)
{
 if (fd < 0)
  snprintf(line, sz, "could not watch %s: it is not open", what);
 else
  snprintf(line, sz, "could not watch %s: too many open streams", what);
}

/**
 * wpe_fd_run_callback - Serve one registration.
 * @e: an active entry with a callback.
 *
 * Its readiness is taken before the callback runs, so neither an outer pass
 * nor a later dispatch serves it a second time; it is busy meanwhile, so a
 * dialog the callback opens does not call it again on data it has not read
 * yet.  A blocking read in a callback therefore never waits on readiness that
 * was already used, which would freeze the editor.
 *
 * Busy belongs to the slot, not to the callback: a callback that deletes its
 * own fd, adds it again and then polls can be entered again on fresh data.
 * Only the debugger's run does that (e_d_run_on_answer, when a stop is
 * followed by the next run, e_d_run_begin); it returns right after the add,
 * as any other caller that needs it must.
 */
static void wpe_fd_run_callback(wpe_fd_entry *e)
{
 int64_t outer = fd_quiet_ms;           /* of the callback that polled again, if one did */

 fd_quiet_ms = e->quiet_ms;
 e->quiet_ms = wpe_clock_ms();          /* the callback reads all there is */
 e->pending = 0;
 e->busy = 1;
 wpe_loop_work++;
 wpe_loop_before();
 e->callback(e->fd, e->data);
 fd_quiet_ms = outer;
 /* The slot may hold another registration now; it is not running (its
    callback could only have run inside this one, and has returned). */
 e->busy = 0;
 wpe_loop_after();
}

/**
 * wpe_fd_release - From inside @fd's own callback: let a wait that callback
 * starts watch @fd again.
 * @fd: the descriptor whose callback is running.
 *
 * For a callback that has already taken everything that woke it and can be
 * entered again safely.  The children's wake pipe is the one: its callback
 * empties the pipe first, then reports each ended child, and a report (Run
 * after a build, a dialog) may wait for another child's end, which only a
 * later byte on that same pipe can bring.
 */
void wpe_fd_release(int fd)
{
 wpe_fd_entry *e = wpe_fd_find(fd);

 if (e)
  e->busy = 0;
}

/**
 * wpe_fd_dispatch - Run the callback registered for fd as if it had woken.
 * @fd: a registered descriptor.
 *
 * Used by a timer that finds a source overdue (a server that never answered):
 * its own callback ends it the same way a hang-up would, so there is one
 * path to the line the user reads, not two.  A callback that is already
 * running (it opened a dialog) is not entered again; the timer finds the
 * source on a later tick.
 */
void wpe_fd_dispatch(int fd)
{
 wpe_fd_entry *e = wpe_fd_find(fd);
 if (e && e->callback && !e->busy)
  wpe_fd_run_callback(e);
}

/**
 * wpe_clock_ms - Milliseconds on the monotonic clock.
 *
 * A timer measured on it keeps its pace when the user or NTP sets the wall
 * clock, so a waiting line never jumps and a deadline never fires early.
 */
int64_t wpe_clock_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (int64_t)ts.tv_sec * WPE_TIMER_MS_PER_S + ts.tv_nsec / WPE_TIMER_NS_PER_MS;
}

/**
 * wpe_timer_find - The live timer with this id.
 * @id: an id wpe_timer_add returned, or anything else.
 * Return: its slot, or NULL when no live timer has that id.
 */
static wpe_timer_entry *wpe_timer_find(int id)
{
 int i;

 if (id == WPE_TIMER_NONE)
  return NULL;
 for (i = 0; i < WPE_TIMER_MAX; i++)
  if (timer_table[i].id == id)
   return &timer_table[i];
 return NULL;
}

/**
 * wpe_timer_free_slot - A slot no timer uses.
 * Return: the slot, or NULL when every slot is taken.
 */
static wpe_timer_entry *wpe_timer_free_slot(void)
{
 int i;

 for (i = 0; i < WPE_TIMER_MAX; i++)
  if (timer_table[i].id == WPE_TIMER_NONE)
   return &timer_table[i];
 return NULL;
}

/**
 * wpe_timer_next_id - An id no live timer has.
 *
 * Ids are not reused while their timer lives, so a caller that deletes a
 * timer it no longer owns cannot stop someone else's.
 */
static int wpe_timer_next_id(void)
{
 do
 {
  if (timer_last_id == INT_MAX)
   timer_last_id = WPE_TIMER_NONE;
  timer_last_id++;
 } while (wpe_timer_find(timer_last_id));
 return timer_last_id;
}

/**
 * wpe_timer_add - Call @cb after @interval_ms, once or every @interval_ms.
 * @interval_ms: the delay (and the period of a repeating timer), in ms.
 * @repeat: 1 to keep firing until wpe_timer_del, 0 for a one-shot.
 * @cb: what runs, from wpe_fd_poll; @data: handed to it.
 *
 * This is what turns a waiting line ("building ... 3s") and ends a wait at
 * its deadline while the child is silent: the editor's own poll wakes for it,
 * on every system, with no thread and no signal.  The callback may add or
 * delete any timer, itself included, and any fd.
 * Return: the timer's id (> 0), or -1 when the table is full or the request
 * is invalid (a repeating timer of 0 ms would wake the loop without end).
 */
int wpe_timer_add(long interval_ms, int repeat, wpe_timer_callback cb, void *data)
{
 wpe_timer_entry *t;

 if (!cb || interval_ms < 0)
  return -1;
 if (repeat && interval_ms == 0)
  return -1;
 t = wpe_timer_free_slot();
 if (!t)
  return -1;
 t->id = wpe_timer_next_id();
 t->due_ms = wpe_clock_ms() + interval_ms;
 t->interval_ms = interval_ms;
 t->repeat = repeat;
 t->in_pass = 0;
 t->callback = cb;
 t->data = data;
 return t->id;
}

/**
 * wpe_timer_del - Stop a timer.
 * @id: what wpe_timer_add returned; 0, an unknown id or one that has already
 * run as a one-shot is ignored.
 *
 * Called when the wait it measured is over, so the idle editor sleeps until
 * a key again instead of waking for a line nobody shows.
 */
void wpe_timer_del(int id)
{
 wpe_timer_entry *t = wpe_timer_find(id);

 if (t)
  t->id = WPE_TIMER_NONE;
}

/* ==== bytes for a child: one queue per descriptor ====

   A child that stops reading (a language server busy indexing, gdb stopped,
   an adapter wedged) fills its pipe; a plain write would then wait inside
   the editor until it reads again, and every key with it.  Here a write
   takes what the descriptor takes now and queues the rest, the loop writes
   the queue when poll() says the descriptor is writable, and a child that
   takes nothing for WPE_FD_WRITE_STALL_MS is named on the status row. */

/**
 * wpe_fd_writer_find - The queue of @fd, if it has one.
 * Return: its slot, or NULL.
 */
static wpe_fd_writer *wpe_fd_writer_find(int fd)
{
 int i;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
  if (writer_table[i].used && writer_table[i].fd == fd)
   return &writer_table[i];
 return NULL;
}

/**
 * wpe_fd_writer_take - The queue of @fd, made when it has none.
 * Return: its slot, or NULL when every slot holds another descriptor's bytes.
 */
static wpe_fd_writer *wpe_fd_writer_take(int fd)
{
 wpe_fd_writer *w = wpe_fd_writer_find(fd);
 int i;

 if (w)
  return w;
 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
 {
  if (writer_table[i].used)
   continue;
  memset(&writer_table[i], 0, sizeof writer_table[i]);
  writer_table[i].used = 1;
  writer_table[i].fd = fd;
  return &writer_table[i];
 }
 return NULL;
}

/**
 * wpe_fd_writer_waiting - The bytes @w still has to write.
 */
static size_t wpe_fd_writer_waiting(const wpe_fd_writer *w)
{
 return w->len - w->off;
}

/**
 * wpe_fd_writer_free - Give @w's slot and memory back.
 */
static void wpe_fd_writer_free(wpe_fd_writer *w)
{
 free(w->buf);
 memset(w, 0, sizeof *w);
}

/**
 * wpe_fd_writer_room - Make room in @w for @n more bytes.
 *
 * Asked before anything is written, so a message that could not be queued
 * is refused whole rather than cut in the middle.
 * Return: 0, or -1 when the memory is not there.
 */
static int wpe_fd_writer_room(wpe_fd_writer *w, size_t n)
{
 size_t waiting = wpe_fd_writer_waiting(w);
 char *grown;

 if (w->off > 0)
 {
  memmove(w->buf, w->buf + w->off, waiting);
  w->off = 0;
  w->len = waiting;
 }
 if (w->cap >= waiting + n)
  return 0;
 grown = realloc(w->buf, waiting + n);
 if (!grown)
  return -1;
 w->buf = grown;
 w->cap = waiting + n;
 return 0;
}

/**
 * wpe_fd_write_say_set - Where the stall line goes (the status row).
 * @say: the editor's status line, or NULL (the C tests).
 */
void wpe_fd_write_say_set(void (*say)(const char *line))
{
 wpe_fd_write_say_hook = say;
}

/**
 * wpe_fd_writer_say_stalled - Tell the user which child stopped reading,
 * how much waits for it, and what ends it.
 */
static void wpe_fd_writer_say_stalled(const wpe_fd_writer *w)
{
 char line[WPE_FD_WRITE_LINE_MAX];

 if (!wpe_fd_write_say_hook)
  return;
 if (w->ends)
  snprintf(line, sizeof line, "%s is not reading its input (%lu bytes waiting): %s",
           w->what, (unsigned long)wpe_fd_writer_waiting(w), w->ends);
 else
  snprintf(line, sizeof line, "%s is not reading its input (%lu bytes waiting)",
           w->what, (unsigned long)wpe_fd_writer_waiting(w));
 wpe_fd_write_say_hook(line);
}

/**
 * wpe_fd_writer_say_reading - Tell the user a child named as stalled reads
 * again, so the stall line does not stand for a child that recovered.
 */
static void wpe_fd_writer_say_reading(const wpe_fd_writer *w)
{
 char line[WPE_FD_WRITE_LINE_MAX];

 if (!wpe_fd_write_say_hook)
  return;
 snprintf(line, sizeof line, "%s is reading its input again", w->what);
 wpe_fd_write_say_hook(line);
}

/**
 * wpe_fd_writer_may_stall - Could @w's child still be named as stalled?
 * Bytes wait for it and the line has not been said since its last byte.
 */
static int wpe_fd_writer_may_stall(const wpe_fd_writer *w)
{
 return w->used && !w->stalled && wpe_fd_writer_waiting(w) > 0;
}

static void wpe_fd_writer_fail_on_loop(wpe_fd_writer *w, int how);

/**
 * wpe_fd_pipe_fill - The bytes a pipe holds that its reader has not read.
 * Return: that number, or -1 when the system does not say.  The writing end
 * answers 0 on FreeBSD, NetBSD and OpenBSD whatever the pipe holds, and it
 * is asked only about a queue with bytes that did not go in, so the pipe is
 * not empty: an answer of 0 is no answer.
 */
static int wpe_fd_pipe_fill(int fd)
{
 int n = 0;

 if (ioctl(fd, FIONREAD, &n) != 0 || n <= 0)
  return -1;
 return n;
}

/**
 * wpe_fd_writer_say_abandoned - Tell the user whose pipe was given up.
 */
static void wpe_fd_writer_say_abandoned(const wpe_fd_writer *w)
{
 char line[WPE_FD_WRITE_LINE_MAX];

 if (!wpe_fd_write_say_hook)
  return;
 snprintf(line, sizeof line, "%s read nothing for %ld s: what was left to send is given up",
          w->what ? w->what : "a reader", w->abandon_idle_ms / 1000L);
 wpe_fd_write_say_hook(line);
}

/**
 * wpe_fd_writer_alive_at_bound - Has the reader of a bounded queue read since
 * the bound began?
 *
 * A reader that takes a few bytes at a time never frees the room the loop
 * waits for before it writes again, so no byte of the queue moves for a
 * long while although the pipe is being emptied.  What the pipe holds
 * is counted: while it falls, the bound begins again.
 * Return: 1 when the reader read, and the bound runs on from now.
 */
static int wpe_fd_writer_alive_at_bound(wpe_fd_writer *w, int64_t now)
{
 int fill = wpe_fd_pipe_fill(w->fd);

 if (fill < 0 || w->abandon_fill < 0 || fill >= w->abandon_fill)
  return 0;
 w->abandon_fill = fill;
 w->abandon_due_ms = now + w->abandon_idle_ms;
 return 1;
}

/**
 * wpe_fd_writer_may_abandon - Is @w a queue its owner handed to the loop
 * with a bound (wpe_fd_close_when_written_within), and bytes waiting?
 *
 * Nobody holds such a descriptor but the loop, so a reader that never reads
 * (a pasting application that stopped) would keep its slot and its pipe for
 * as long as the editor runs.  A queue handed over without a bound waits
 * for its child as long as the child takes: a program that starts slowly
 * (a JVM, an engine on a loaded machine) still gets all of its input.
 */
static int wpe_fd_writer_may_abandon(const wpe_fd_writer *w)
{
 return w->used && w->close_when_empty && w->abandon_idle_ms > 0 &&
        wpe_fd_writer_waiting(w) > 0;
}

/**
 * wpe_fd_writers_ms_to_stall - How long until a child with bytes waiting
 * has taken none for WPE_FD_WRITE_STALL_MS.
 *
 * The loop bounds its sleep by it as it does by its timers, but it takes
 * no timer: the line that tells the user why nothing happens must come
 * even when every timer is held by waiting lines and children's ends.
 * Return: 0 when one is due, WPE_POLL_FOREVER when none can stall.
 */
static int wpe_fd_writers_ms_to_stall(void)
{
 int64_t now = wpe_clock_ms(), due = 0;
 int i, any = 0;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
 {
  const wpe_fd_writer *w = &writer_table[i];

  if (wpe_fd_writer_may_abandon(w) && (!any || w->abandon_due_ms < due))
  {
   due = w->abandon_due_ms;
   any = 1;
  }
  if (!wpe_fd_writer_may_stall(w))
   continue;
  if (!any || w->stall_due_ms < due)
   due = w->stall_due_ms;
  any = 1;
 }
 if (!any)
  return WPE_POLL_FOREVER;
 if (due <= now)
  return 0;
 if (due - now > INT_MAX)
  return INT_MAX;
 return (int)(due - now);
}

/**
 * wpe_fd_writers_say_due - Name each child that has taken no byte for
 * WPE_FD_WRITE_STALL_MS, once, after each poll.
 * Return: the lines said (each counts as the loop's work).
 */
static int wpe_fd_writers_say_due(void)
{
 int64_t now = wpe_clock_ms();
 int i, said = 0;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
 {
  wpe_fd_writer *w = &writer_table[i];

  if (wpe_fd_writer_may_abandon(w) && w->abandon_due_ms <= now)
  {
   if (wpe_fd_writer_alive_at_bound(w, now))
    continue;                          /* it reads, slowly: the bound begins again */
   wpe_fd_writer_say_abandoned(w);
   wpe_fd_writer_fail_on_loop(w, WPE_FD_WRITE_REFUSED);   /* the reader is gone: slot and pipe go back */
   wpe_loop_work++;
   said++;
   continue;
  }
  if (!wpe_fd_writer_may_stall(w) || w->stall_due_ms > now)
   continue;
  w->stalled = 1;
  wpe_loop_work++;
  wpe_fd_writer_say_stalled(w);
  said++;
 }
 return said;
}

/**
 * wpe_fd_writer_progress - The child took bytes: its stall clock starts
 * again, and a stall line said for it is taken back.
 */
static void wpe_fd_writer_progress(wpe_fd_writer *w)
{
 w->stall_due_ms = wpe_clock_ms() + WPE_FD_WRITE_STALL_MS;
 w->abandon_due_ms = wpe_clock_ms() + w->abandon_idle_ms;
 w->abandon_fill = wpe_fd_pipe_fill(w->fd);
 if (!w->stalled)
  return;
 w->stalled = 0;
 wpe_fd_writer_say_reading(w);
}

/**
 * wpe_fd_is_nonblocking - Does a write on @fd return at once?
 *
 * The queue cannot keep the editor going on a descriptor that blocks: the
 * one write it makes would wait for the child.  A descriptor that is not
 * open answers no as well.
 */
static int wpe_fd_is_nonblocking(int fd)
{
 int fl = fcntl(fd, F_GETFL, 0);

 return fl >= 0 && (fl & O_NONBLOCK);
}

/**
 * wpe_fd_write_once - One write(2) of what @fd takes now.
 * @taken: set to the bytes written (0 when the child's pipe is full).
 * Return: WPE_FD_WRITE_SENT (whatever was taken), WPE_FD_WRITE_CLOSED when
 * the child's end is gone, WPE_FD_WRITE_REFUSED on any other error.
 */
static int wpe_fd_write_once(int fd, const char *buf, size_t n, size_t *taken)
{
 ssize_t r;

 *taken = 0;
 do
  r = write(fd, buf, n);
 while (r < 0 && errno == EINTR);
 if (r >= 0)
 {
  *taken = (size_t)r;
  return WPE_FD_WRITE_SENT;
 }
 if (errno == EAGAIN || errno == EWOULDBLOCK)
  return WPE_FD_WRITE_SENT;
 if (errno == EPIPE)
  return WPE_FD_WRITE_CLOSED;
 return WPE_FD_WRITE_REFUSED;
}

/**
 * wpe_fd_write_owner_find - The entry of the one who is told when @fd's
 * queue fails.
 * Return: the entry, or NULL.
 */
static wpe_fd_write_owner *wpe_fd_write_owner_find(int fd)
{
 int i;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
  if (write_owner_table[i].used && write_owner_table[i].fd == fd)
   return &write_owner_table[i];
 return NULL;
}

/**
 * wpe_fd_write_failed_set - Name who is told when @fd's queue fails on the
 * loop.
 * @fd: a child's input, written with wpe_fd_write; @tell: what the loop
 * calls, once, after the walk of the writers (see wpe_fd_write_failed_fn);
 * @data: handed to @tell.
 *
 * For a client that owes its user an end when the child stops reading its
 * input while bytes wait: a queued request that fails on the loop is then
 * told at once, not after its deadline.  A second call for the same
 * descriptor replaces the first.  A descriptor handed to
 * wpe_fd_close_when_written has no such owner: the loop closes it and its
 * failure reaches nobody.
 * Return: 0, or -1 when @fd is negative, @tell is NULL, every entry is taken
 * or @fd's queue is to be closed by the loop.
 */
int wpe_fd_write_failed_set(int fd, wpe_fd_write_failed_fn tell, void *data)
{
 wpe_fd_write_owner *o;
 const wpe_fd_writer *w;
 int i;

 if (fd < 0 || !tell)
  return -1;
 w = wpe_fd_writer_find(fd);
 if (w && w->close_when_empty)
  return -1;
 o = wpe_fd_write_owner_find(fd);
 for (i = 0; !o && i < WPE_FD_WRITERS_MAX; i++)
  if (!write_owner_table[i].used)
   o = &write_owner_table[i];
 if (!o)
  return -1;
 o->used = 1;
 o->fd = fd;
 o->failed = 0;
 o->how = WPE_FD_WRITE_REFUSED;
 o->tell = tell;
 o->data = data;
 return 0;
}

/**
 * wpe_fd_write_failed_forget - Nobody is told of @fd's queue any more.
 * @fd: the descriptor; none named, or one with no owner, is ignored.
 *
 * An end that was marked and not yet told is never told: the owner closed
 * the descriptor (or handed it to the loop) first.
 */
void wpe_fd_write_failed_forget(int fd)
{
 wpe_fd_write_owner *o = wpe_fd_write_owner_find(fd);

 if (o)
  memset(o, 0, sizeof *o);
}

/**
 * wpe_fd_write_owner_mark - Note that @fd's queue failed on the loop.
 * @how: WPE_FD_WRITE_CLOSED or WPE_FD_WRITE_REFUSED.
 *
 * Nothing is called here: the walk of the writers is still running, and the
 * owner is told after it (wpe_fd_tell_failures).  A descriptor with no owner
 * is left alone.
 */
static void wpe_fd_write_owner_mark(int fd, int how)
{
 wpe_fd_write_owner *o = wpe_fd_write_owner_find(fd);

 if (!o)
  return;
 o->failed = 1;
 o->how = how;
}

/**
 * wpe_fd_write_owner_take_failed - Take out the first entry whose queue
 * failed.
 * @out: receives a copy of it; the entry itself is freed, so a failure is
 * told once and a number reused afterwards starts with no owner.
 * Return: 1 when one was taken, 0 when none is left.
 */
static int wpe_fd_write_owner_take_failed(wpe_fd_write_owner *out)
{
 int i;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
 {
  if (!write_owner_table[i].used || !write_owner_table[i].failed)
   continue;
  *out = write_owner_table[i];
  memset(&write_owner_table[i], 0, sizeof write_owner_table[i]);
  return 1;
 }
 return 0;
}

/**
 * wpe_fd_tell_failures - Tell each owner whose queue failed in this pass.
 *
 * Run after the walk of the writers and before any reader is served, so what
 * an owner does (close its descriptors, open others that reuse a number,
 * write, start a child) never meets the walk's own view of the table.  Each
 * call sits between the loop's two hooks like any other callback, and counts
 * as the loop's work.  The user gets the end of a session the moment its
 * input is lost, not when its deadline comes.
 */
static void wpe_fd_tell_failures(void)
{
 wpe_fd_write_owner o;

 while (wpe_fd_write_owner_take_failed(&o))
 {
  wpe_loop_work++;
  wpe_loop_before();
  o.tell(o.fd, o.how, o.data);
  wpe_loop_after();
 }
}

/**
 * wpe_loop_owed_set - Name the one call the loop owes.
 * @fn: what wpe_loop_owe() asks the loop to run.
 *
 * Set once, by the owner of the sessions' ends.  The same function again is
 * accepted.
 * Return: 0, or -1 when @fn is NULL or another call is already named.
 */
int wpe_loop_owed_set(wpe_loop_owed_fn fn)
{
 if (!fn)
  return -1;
 if (loop_owed_fn && loop_owed_fn != fn)
  return -1;
 loop_owed_fn = fn;
 return 0;
}

/**
 * wpe_loop_owe - Ask the loop to run the owed call once, at the end of its
 * current or next pass.
 *
 * Never inside the caller, so what an end tells its host does not run under
 * the engine that signalled it.  The loop does not sleep while the call is
 * owed, and a wait counts it as something that can make its condition hold.
 */
void wpe_loop_owe(void)
{
 loop_owed_flag = 1;
}

/** wpe_loop_owed_pending - Is the call owed and named? */
static int wpe_loop_owed_pending(void)
{
 return loop_owed_fn && loop_owed_flag;
}

/**
 * wpe_loop_owed_run - Run the owed call if it is asked for.
 *
 * The flag goes down before the call, so a wpe_loop_owe() made inside it is
 * served by the next pass, once.  The call counts as the loop's work and
 * runs between the two hooks.
 * Return: 1 when it ran, else 0.
 */
static int wpe_loop_owed_run(void)
{
 if (!wpe_loop_owed_pending())
  return 0;
 loop_owed_flag = 0;
 wpe_loop_work++;
 wpe_loop_before();
 loop_owed_fn();
 wpe_loop_after();
 return 1;
}

/**
 * wpe_fd_writer_finish - @w has nothing more to write, or its queue failed:
 * give its slot back, and close its descriptor when its owner handed the
 * close to the loop.
 * @w: the queue, emptied or failed.
 *
 * The close goes through wpe_fd_close, the file's one close, so the owner
 * entry of the number goes with it and a number reused later never reaches
 * the old owner.
 */
static void wpe_fd_writer_finish(wpe_fd_writer *w)
{
 int fd = w->fd, close_it = w->close_when_empty;

 wpe_fd_writer_free(w);
 if (!close_it)
  return;
 wpe_fd_close(fd);
}

/**
 * wpe_fd_writer_fail_on_loop - @w's queue failed inside the loop: the queue
 * goes and the owner is marked, to be told after the walk.
 * @how: WPE_FD_WRITE_CLOSED or WPE_FD_WRITE_REFUSED.
 *
 * The one place a queue is dropped for a failure the loop found.
 */
static void wpe_fd_writer_fail_on_loop(wpe_fd_writer *w, int how)
{
 wpe_fd_write_owner_mark(w->fd, how);
 wpe_fd_writer_finish(w);
}

/**
 * wpe_fd_writer_fail_at_call - @w's queue failed inside a call that returns
 * the result: the queue goes, the owner entry stays, nobody is called.
 *
 * The caller reads the result; telling the owner as well would tell it twice,
 * under the caller's own frame.
 */
static void wpe_fd_writer_fail_at_call(wpe_fd_writer *w)
{
 wpe_fd_writer_finish(w);
}

/**
 * wpe_fd_writer_lost_number - @w's descriptor was closed without
 * wpe_fd_close: the queue goes and the owner is marked REFUSED.
 *
 * Never a close: the number is not the loop's any more, and may belong to
 * another descriptor already.
 */
static void wpe_fd_writer_lost_number(wpe_fd_writer *w)
{
 wpe_fd_write_owner_mark(w->fd, WPE_FD_WRITE_REFUSED);
 wpe_fd_writer_free(w);
}

/**
 * wpe_fd_writer_flush - Write what @w's descriptor takes now.
 * Return: WPE_FD_WRITE_SENT once nothing waits (@w is then free),
 * WPE_FD_WRITE_QUEUED while bytes wait, or WPE_FD_WRITE_CLOSED /
 * WPE_FD_WRITE_REFUSED when the descriptor failed.  A failed queue is left
 * to the caller, who drops it (wpe_fd_writer_fail_on_loop or
 * wpe_fd_writer_fail_at_call).
 */
static int wpe_fd_writer_flush(wpe_fd_writer *w)
{
 size_t taken;
 int r = wpe_fd_write_once(w->fd, w->buf + w->off, wpe_fd_writer_waiting(w),
                           &taken);

 if (r != WPE_FD_WRITE_SENT)
  return r;
 if (taken > 0)
 {
  w->off += taken;
  wpe_fd_writer_progress(w);
 }
 if (wpe_fd_writer_waiting(w))
  return WPE_FD_WRITE_QUEUED;
 wpe_fd_writer_finish(w);
 return WPE_FD_WRITE_SENT;
}

/**
 * wpe_fd_writer_queue_rest - Write @buf now as far as @w's descriptor takes
 * it, and keep the rest, room for it made before the write.
 * Return: as wpe_fd_write.
 */
static int wpe_fd_writer_queue_rest(wpe_fd_writer *w, const char *buf, size_t n)
{
 size_t taken;
 int r;

 if (wpe_fd_writer_room(w, n) != 0)
  return WPE_FD_WRITE_REFUSED;
 r = wpe_fd_write_once(w->fd, buf, n, &taken);
 if (r != WPE_FD_WRITE_SENT)
  return r;
 if (taken == n)
  return WPE_FD_WRITE_SENT;
 memcpy(w->buf + w->len, buf + taken, n - taken);
 w->len += n - taken;
 w->stall_due_ms = wpe_clock_ms() + WPE_FD_WRITE_STALL_MS;
 return WPE_FD_WRITE_QUEUED;
}

/**
 * wpe_fd_writer_append - Put @buf behind the bytes @w already holds.
 *
 * Nothing is written now: what waits goes first, so a command is never
 * mixed into the one before it.  The queue is bounded: bytes that would take
 * it past WPE_FD_WRITE_QUEUE_MAX are refused whole.
 * Return: WPE_FD_WRITE_QUEUED or WPE_FD_WRITE_REFUSED.
 */
static int wpe_fd_writer_append(wpe_fd_writer *w, const char *buf, size_t n)
{
 if (n > (size_t)WPE_FD_WRITE_QUEUE_MAX ||
     wpe_fd_writer_waiting(w) > (size_t)WPE_FD_WRITE_QUEUE_MAX - n)
  return WPE_FD_WRITE_REFUSED;
 if (wpe_fd_writer_room(w, n) != 0)
  return WPE_FD_WRITE_REFUSED;
 memcpy(w->buf + w->len, buf, n);
 w->len += n;
 return WPE_FD_WRITE_QUEUED;
}

/**
 * wpe_fd_write - Send @n bytes of @buf to a child, never waiting for it.
 * @fd: the child's input, non-blocking; @what: names the child in the stall
 * line ("gdb", "the language server"); @ends: what ends it, said after the
 * stall line ("Debug > Quit ends the session"), or NULL.
 *
 * The bytes go out whole and in the order given, behind what is queued for
 * @fd already; what the child does not take now is written by the loop when
 * it can take more, so the user keeps typing while a child is busy.  If the
 * child takes nothing for WPE_FD_WRITE_STALL_MS, the status row says which
 * child stopped reading and how to end it, once.
 * Return: WPE_FD_WRITE_SENT when every byte went out; WPE_FD_WRITE_QUEUED
 * when some wait; WPE_FD_WRITE_REFUSED, nothing written, when the queue is
 * full, @fd is closed or would block, or no queue is free;
 * WPE_FD_WRITE_CLOSED when the child closed its input (its queue is gone).
 */
int wpe_fd_write(int fd, const void *buf, size_t n, const char *what,
                 const char *ends)
{
 wpe_fd_writer *w;
 int r;

 if (fd < 0 || !wpe_fd_is_nonblocking(fd))
  return WPE_FD_WRITE_REFUSED;
 if (n == 0)
  return WPE_FD_WRITE_SENT;
 w = wpe_fd_writer_take(fd);
 if (!w)
  return WPE_FD_WRITE_REFUSED;
 w->what = what;
 w->ends = ends;
 if (wpe_fd_writer_waiting(w))
  return wpe_fd_writer_append(w, (const char *)buf, n);
 r = wpe_fd_writer_queue_rest(w, (const char *)buf, n);
 if (r != WPE_FD_WRITE_QUEUED)
  wpe_fd_writer_free(w);
 return r;
}

/**
 * wpe_fd_write_flush - Write now what @fd's child takes of its queue.
 *
 * For a caller that wants the queue to leave at once and reads the result
 * itself.  A queue that fails here is dropped and the failure is returned;
 * the owner of the descriptor (wpe_fd_write_failed_set) is not called, since
 * the caller has the answer and a second telling would run under its frame.
 * Return: as wpe_fd_writer_flush; WPE_FD_WRITE_SENT when nothing waits.
 */
int wpe_fd_write_flush(int fd)
{
 wpe_fd_writer *w = wpe_fd_writer_find(fd);
 int r;

 if (!w)
  return WPE_FD_WRITE_SENT;
 r = wpe_fd_writer_flush(w);
 if (r == WPE_FD_WRITE_CLOSED || r == WPE_FD_WRITE_REFUSED)
  wpe_fd_writer_fail_at_call(w);
 return r;
}

/**
 * wpe_fd_write_pending - The bytes still queued for @fd.
 */
long wpe_fd_write_pending(int fd)
{
 const wpe_fd_writer *w = wpe_fd_writer_find(fd);

 if (!w)
  return 0;
 return (long)wpe_fd_writer_waiting(w);
}

/**
 * wpe_fd_writer_forget - Drop @fd's queue, if any.
 */
static void wpe_fd_writer_forget(int fd)
{
 wpe_fd_writer *w = wpe_fd_writer_find(fd);

 if (!w)
  return;
 wpe_fd_writer_free(w);
}

/**
 * wpe_fd_close - Close a descriptor the loop may know: its queued bytes are
 * forgotten, it is no longer watched, then it is closed.
 * @fd: the descriptor; a negative one is left alone.
 *
 * The one way a child's input is closed.  A child being ended will not
 * read what waits for it, and the number is free again the moment close()
 * returns: the next pipe, socket or file the editor opens may get it, and
 * must never be written the old child's bytes or be served its old reader.
 * Return: what close() returned, or 0 for a negative @fd.
 */
int wpe_fd_close(int fd)
{
 if (fd < 0)
  return 0;
 wpe_fd_write_failed_forget(fd);
 wpe_fd_writer_forget(fd);
 wpe_fd_del(fd);
 return close(fd);
}

/**
 * wpe_fd_close_when_written - Close a child's input once every byte queued
 * for it has gone out.
 * @fd: the descriptor, written with wpe_fd_write; a negative one is left alone.
 *
 * For a child that reads its input to the end before it answers (the claude
 * command line reads the whole prompt, a plain-text agent its task): the end
 * of file reaches it right after the last byte, never before, so a long
 * prompt arrives whole however slowly it is read, and the editor does not
 * wait for that.  A child that ends first takes the queue with it (the write
 * says EPIPE) and the descriptor is closed then.  The caller hands the
 * descriptor over: it never names @fd again, since the number may belong to
 * another descriptor once the loop has closed it.  For the same reason it has
 * no owner for a failed queue (wpe_fd_write_failed_set): the loop closes it
 * and tells nobody.
 * Return: 0 when it was closed now (nothing waited), 1 when the loop closes it.
 */
int wpe_fd_close_when_written(int fd)
{
 wpe_fd_writer *w;

 if (fd < 0)
  return 0;
 wpe_fd_write_failed_forget(fd);
 w = wpe_fd_writer_find(fd);
 if (!w || !wpe_fd_writer_waiting(w))
 {
  wpe_fd_close(fd);
  return 0;
 }
 w->close_when_empty = 1;
 return 1;
}

/**
 * wpe_fd_close_when_written_within - As wpe_fd_close_when_written, and the
 * loop drops the queue and closes @fd when its reader takes no byte for
 * @idle_ms.
 * @fd: the descriptor; @idle_ms: how long without a byte the reader may be
 * silent, 1 or more.
 *
 * For an owner whose reader is a stranger that may stop for good (the
 * application pasting the editor's copied text): the slot and the pipe come
 * back instead of staying for the whole session.  A reader that is a child
 * the editor started uses wpe_fd_close_when_written, which waits as long as
 * the child takes to start reading.
 * Return: as wpe_fd_close_when_written.
 */
int wpe_fd_close_when_written_within(int fd, long idle_ms)
{
 wpe_fd_writer *w;
 int handed = wpe_fd_close_when_written(fd);

 if (handed != 1 || idle_ms < 1)
  return handed;
 w = wpe_fd_writer_find(fd);
 if (w)
 {
  w->abandon_idle_ms = idle_ms;
  w->abandon_due_ms = wpe_clock_ms() + idle_ms;
  w->abandon_fill = wpe_fd_pipe_fill(fd);
 }
 return handed;
}

/**
 * wpe_fd_write_stalled - Has the user been told @fd's child stopped reading?
 * Return: 1 from the stall line until the child takes a byte, else 0.
 */
int wpe_fd_write_stalled(int fd)
{
 const wpe_fd_writer *w = wpe_fd_writer_find(fd);

 return w && w->stalled;
}

/**
 * wpe_fd_writers_waiting - Does any child have bytes waiting?
 */
static int wpe_fd_writers_waiting(void)
{
 int i;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
  if (writer_table[i].used && wpe_fd_writer_waiting(&writer_table[i]))
   return 1;
 return 0;
}

/**
 * wpe_fd_collect_writers - Add each descriptor with bytes waiting to the
 * poll() set, for POLLOUT.
 * @pfd: the set, @n entries filled already; @wmap: for each entry added,
 * its writer slot.
 * Return: the entries added.
 *
 * A writable descriptor with nothing to write is never in the set, so an
 * idle child's pipe does not wake the loop.
 */
static int wpe_fd_collect_writers(struct pollfd *pfd, int n, int *wmap)
{
 int i, added = 0;

 for (i = 0; i < WPE_FD_WRITERS_MAX; i++)
 {
  if (!writer_table[i].used || !wpe_fd_writer_waiting(&writer_table[i]))
   continue;
  pfd[n + added].fd = writer_table[i].fd;
  pfd[n + added].events = POLLOUT;
  pfd[n + added].revents = 0;
  wmap[added] = i;
  added++;
 }
 return added;
}

/**
 * wpe_fd_flush_one - Write one queue poll() found writable.
 * @w: the queue; @revents: what poll() reported for its descriptor.
 *
 * A descriptor closed behind the loop (POLLNVAL) loses its queue and its
 * owner is marked REFUSED.  Else the queue is written, and a failure drops
 * it and marks its owner.  Nothing is told here: the walk is still running.
 */
static void wpe_fd_flush_one(wpe_fd_writer *w, short revents)
{
 int r;

 if (revents & POLLNVAL)            /* closed without wpe_fd_close */
 {
  wpe_fd_writer_lost_number(w);
  return;
 }
 r = wpe_fd_writer_flush(w);
 if (r == WPE_FD_WRITE_CLOSED || r == WPE_FD_WRITE_REFUSED)
  wpe_fd_writer_fail_on_loop(w, r);
}

/**
 * wpe_fd_flush_ready - Write the queues poll() found writable.
 * @pfd: the writers' part of the set; @wmap: their slots; @n: how many.
 *
 * A hang-up or an error is written to as well: the write says EPIPE and the
 * queue goes, while the child's read side reports its end as it always has.
 * A queue that failed is told to its owner after the whole walk, so what the
 * owner does meets no slot or number this walk still holds.
 * Each flush counts as the loop's work, so a wait that a flush woke asks its
 * condition again instead of taking it for a key.
 */
static void wpe_fd_flush_ready(const struct pollfd *pfd, const int *wmap, int n)
{
 int i;

 for (i = 0; i < n; i++)
 {
  wpe_fd_writer *w = &writer_table[wmap[i]];

  if (!pfd[i].revents || !w->used || w->fd != pfd[i].fd)
   continue;
  wpe_loop_work++;
  wpe_fd_flush_one(w, pfd[i].revents);
 }
 wpe_fd_tell_failures();
}

/**
 * wpe_timer_ms_to_nearest - How long until the next timer is due.
 * Return: 0 when one is overdue, WPE_POLL_FOREVER when there is none.
 */
static int wpe_timer_ms_to_nearest(void)
{
 int64_t now = wpe_clock_ms();
 int64_t nearest = INT_MAX;
 int i, any = 0;

 for (i = 0; i < WPE_TIMER_MAX; i++)
 {
  if (timer_table[i].id == WPE_TIMER_NONE)
   continue;
  any = 1;
  if (timer_table[i].due_ms - now < nearest)
   nearest = timer_table[i].due_ms - now;
 }
 if (!any)
  return WPE_POLL_FOREVER;
 if (nearest < 0)
  return 0;
 return (int)nearest;
}

/**
 * wpe_timer_bound_wait - The poll() timeout once the timers are counted.
 * @timeout_ms: the caller's bound, or WPE_POLL_FOREVER.
 *
 * An editor sleeping until a key still wakes in time to turn a waiting line
 * or to end a wait whose deadline has come.
 */
static int wpe_timer_bound_wait(int timeout_ms)
{
 int until = wpe_timer_ms_to_nearest();

 if (until == WPE_POLL_FOREVER)
  return timeout_ms;
 if (timeout_ms == WPE_POLL_FOREVER || until < timeout_ms)
  return until;
 return timeout_ms;
}

/**
 * wpe_fd_poll_bound - The poll() timeout once the timers and the children
 * that may stall are counted.
 * @timeout_ms: the caller's bound, or WPE_POLL_FOREVER.
 *
 * An editor sleeping until a key still wakes in time to say which child
 * stopped reading its input.  It does not sleep at all while the owed call
 * is asked for: an end that is told is told now, not at the next key.
 */
static int wpe_fd_poll_bound(int timeout_ms)
{
 int bound = wpe_timer_bound_wait(timeout_ms);
 int stall = wpe_fd_writers_ms_to_stall();

 if (wpe_loop_owed_pending())
  return WPE_POLL_NOW;
 if (stall == WPE_POLL_FOREVER)
  return bound;
 if (bound == WPE_POLL_FOREVER || stall < bound)
  return stall;
 return bound;
}

/**
 * wpe_timer_rearm - Set a repeating timer's next due time.
 * @t: the timer that is firing; @now: the time of this pass.
 *
 * The next tick follows the last due time, so the pace does not drift; a
 * timer that fell an interval or more behind (the editor was busy) restarts
 * from now, so the user never sees a burst of catch-up ticks.
 */
static void wpe_timer_rearm(wpe_timer_entry *t, int64_t now)
{
 t->due_ms += t->interval_ms;
 if (t->due_ms <= now)
  t->due_ms = now + t->interval_ms;
}

/**
 * wpe_timer_fire - Run one due timer.
 * @t: the timer; @now: the time of this pass.
 *
 * The timer is re-armed or freed before its callback runs, so a callback
 * that deletes it, adds another into its slot, or polls again in a nested
 * key loop (a dialog) finds the table consistent.
 */
static void wpe_timer_fire(wpe_timer_entry *t, int64_t now)
{
 wpe_timer_callback cb = t->callback;
 void *data = t->data;

 if (t->repeat)
  wpe_timer_rearm(t, now);
 else
  t->id = WPE_TIMER_NONE;
 wpe_loop_work++;
 wpe_loop_before();
 cb(data);
 wpe_loop_after();
}

/**
 * wpe_timer_mark_pass - Note which timers a firing pass may run.
 *
 * A timer added by a callback during the pass waits for the next poll, so a
 * callback that re-adds a timer due at once cannot keep the pass from ending.
 */
static void wpe_timer_mark_pass(void)
{
 int i;

 for (i = 0; i < WPE_TIMER_MAX; i++)
  timer_table[i].in_pass = (timer_table[i].id != WPE_TIMER_NONE);
}

/**
 * wpe_timer_run_due - Run every timer that is due.
 * Return: how many ran.
 */
static int wpe_timer_run_due(void)
{
 int64_t now = wpe_clock_ms();
 int i, fired = 0;

 wpe_timer_mark_pass();
 for (i = 0; i < WPE_TIMER_MAX; i++)
 {
  wpe_timer_entry *t = &timer_table[i];

  if (t->id == WPE_TIMER_NONE || !t->in_pass)
   continue;
  t->in_pass = 0;
  if (t->due_ms > now)
   continue;
  wpe_timer_fire(t, now);
  fired++;
 }
 return fired;
}

/**
 * wpe_timer_pending - Is any timer live?
 */
static int wpe_timer_pending(void)
{
 return wpe_timer_ms_to_nearest() != WPE_POLL_FOREVER;
}

/**
 * wpe_fd_watched - Does this poll watch the entry?
 * @e: a row of fd_table.
 *
 * Not while its callback runs: a dialog that callback opens polls again, and
 * the data the callback is about to read would call it once more, or wake
 * the dialog's loop without end.  An fd the running code turned into a
 * wake-only watch (to wait on it itself) is watched, since nothing is called.
 */
static int wpe_fd_watched(const wpe_fd_entry *e)
{
 if (!e->active)
  return 0;
 if (e->busy && e->callback)
  return 0;
 return 1;
}

/**
 * wpe_fd_collect - Fill the poll() set from the registered fds.
 * @pfd: the set; @map: for each entry of the set, its row in fd_table.
 * Return: how many entries were filled.
 */
static int wpe_fd_collect(struct pollfd *pfd, int *map)
{
 int n = 0, i;

 for (i = 0; i < fd_count; i++)
 {
  if (!wpe_fd_watched(&fd_table[i]))
   continue;
  pfd[n].fd = fd_table[i].fd;
  pfd[n].events = fd_table[i].events;
  pfd[n].revents = 0;
  map[n] = i;
  n++;
 }
 return n;
}

/**
 * wpe_fd_note_ready - Keep what poll() reported on each fd it watched.
 * @pfd: the set poll() filled; @map: its rows in fd_table; @n: its size.
 *
 * A nested poll replaces the outer one's report with a fresher one, and
 * serves it, so the outer pass finds nothing left on that fd.
 */
static void wpe_fd_note_ready(const struct pollfd *pfd, const int *map, int n)
{
 int i;

 for (i = 0; i < n; i++)
  fd_table[map[i]].pending = pfd[i].revents;
}

/* The longest a sleeping loop takes to be woken and run, on a busy machine. */
#define WPE_FD_WAKE_LAG_MS 100

/* What one wait tells of the descriptors. */
typedef struct {
 int64_t quiet_ms;      /* nothing was there yet */
 int slept;             /* that holds for those it reported too; else they were ready before it */
} wpe_fd_round;

/** wpe_fd_quiet_ms - See we_fdloop.h. */
int64_t wpe_fd_quiet_ms(void)
{
 return fd_quiet_ms;
}

/**
 * wpe_fd_sleep - poll(), and tell since when what it reports can have been there.
 * @pfd, @n: the set; @bound: the longest wait, as poll() takes it; @r: receives what the wait tells.
 *
 * What is there at once came while the loop was at other work.  What ended a sleep came just before the loop ran
 * again.
 * Return: as poll().
 */
static int wpe_fd_sleep(struct pollfd *pfd, int n, int bound, wpe_fd_round *r)
{
 int64_t woke;
 int ready;

 r->quiet_ms = wpe_clock_ms();
 r->slept = 0;
 ready = poll(pfd, n, WPE_POLL_NOW);
 if (ready != 0 || bound == WPE_POLL_NOW)
  return ready;
 ready = poll(pfd, n, bound);
 woke = wpe_clock_ms() - WPE_FD_WAKE_LAG_MS;
 if (woke > r->quiet_ms)
  r->quiet_ms = woke;
 r->slept = 1;
 return ready;
}

/**
 * wpe_fd_note_quiet - Keep for each descriptor since when what is unread on it can have been there.
 * @r: what the wait told.
 *
 * One that was ready before the wait keeps its moment, however many nested waits report it again before it is
 * served.  One that is not watched (its callback opened a box, or it is muted) moves on with every wait: what comes
 * while a question is up is dated from its end, so that what the user saves meanwhile stays his.
 */
static void wpe_fd_note_quiet(const wpe_fd_round *r)
{
 int i;

 for (i = 0; i < fd_count; i++)
  if (fd_table[i].active && (r->slept || !fd_table[i].pending))
   fd_table[i].quiet_ms = r->quiet_ms;
}

/**
 * wpe_fd_serve - Act on what poll() reported for one fd.
 * @e: the entry; @re: its report.
 */
static void wpe_fd_serve(wpe_fd_entry *e, short re)
{
 e->pending = 0;
 if (re & POLLNVAL)                     /* fd already closed: cannot be polled    */
 {
  wpe_fd_del(e->fd);
  return;
 }
 /* POLLHUP / POLLERR (EOF or error) MUST dispatch too: the read callback drains
    the last bytes, sees EOF and unregisters the fd.  Without it a dead server
    fd -- an LSP or debug child that exited -- keeps poll() returning instantly
    with revents set but NO POLLIN (the case when no buffered data is left, e.g.
    a server that crashed at start-up), nothing reaps it, and the input loop
    spins at 100% CPU.  The per-callback "detect dead server" guard only fires
    when it is actually called, i.e. on POLLIN; this makes it fire on hang-up
    too, on every platform regardless of how the EOF is delivered.
    POLLOUT is dispatched for an fd that asked for it; only fds registered
    with POLLOUT can report it, so read-only fds are not woken by it. */
 if (!(re & WPE_FD_SERVED_EVENTS))
  return;
 if (e->callback)
  wpe_fd_run_callback(e);
 else if (re & (POLLHUP | POLLERR))     /* wake-only fd (stdin, X11) hung up:      */
  wpe_fd_del(e->fd);                    /* drop it -- nobody can reap it, would spin */
 /* else a wake-only POLLIN just unblocks the poll; the loop reads it itself.  */
}

/**
 * wpe_fd_run_ready - Serve every report this poll left unserved.
 * @map: the rows in fd_table this poll watched; @n: how many.
 *
 * Each report is served at most once, however deep the dialogs a callback
 * opens: a row whose report a nested poll or a dispatch already served, that
 * a callback removed, or that a callback filled with a new registration, has
 * none left and waits for the next poll.
 */
static void wpe_fd_run_ready(const int *map, int n)
{
 int i;

 for (i = 0; i < n; i++)
 {
  wpe_fd_entry *e = &fd_table[map[i]];

  if (!e->active || !e->pending)
   continue;
  wpe_fd_serve(e, e->pending);
 }
}

/* The signal pipe: a handler writes one byte, every sleep of the loop watches
   the read end.  Not in fd_table: it is no source, so a wait with nothing else
   to wait for still ends at once, as wpe_loop_has_sources says. */
#define WPE_SIGNAL_NONE (-1)
#define WPE_SIGNAL_DRAIN 64
static int wpe_signal_rd = WPE_SIGNAL_NONE;
static int wpe_signal_wr = WPE_SIGNAL_NONE;

/**
 * wpe_signal_end_nonblocking - Make one end of the signal pipe non-blocking
 * and closed on exec.
 * @fd: the end.  Return: 0, or -1 when the system refused.
 *
 * The handler's write must never block, and a command the editor starts must
 * not inherit the pipe.
 */
static int wpe_signal_end_nonblocking(int fd)
{
 int flags = fcntl(fd, F_GETFL);

 if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
  return -1;
 flags = fcntl(fd, F_GETFD);
 if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0)
  return -1;
 return 0;
}

/**
 * wpe_loop_signal_open - Make the pipe a signal handler wakes the loop by.
 *
 * Called once before the handler is installed; calling it again changes
 * nothing.  A handler that sets what a wait asks for and then calls
 * wpe_loop_signal_wake() ends that wait at once, also when the signal came
 * between the wait's look at its condition and its sleep.
 * Return: 0, or -1 when no pipe could be made.
 */
int wpe_loop_signal_open(void)
{
 int fds[2];

 if (wpe_signal_rd != WPE_SIGNAL_NONE)
  return 0;
 if (pipe(fds) < 0)
  return -1;
 if (wpe_signal_end_nonblocking(fds[0]) < 0 ||
     wpe_signal_end_nonblocking(fds[1]) < 0)
 {
  wpe_fd_close(fds[0]);
  wpe_fd_close(fds[1]);
  return -1;
 }
 wpe_signal_wr = fds[1];
 wpe_signal_rd = fds[0];
 return 0;
}

/**
 * wpe_loop_signal_wake - In a signal handler: end the sleep the loop is in,
 * or is about to go into.
 *
 * One write() to a non-blocking pipe, safe in a handler; errno is kept.  A
 * full pipe already holds a wake-up.  Without wpe_loop_signal_open it does
 * nothing.
 */
void wpe_loop_signal_wake(void)
{
 static const char wake = 1;
 int saved_errno = errno;

 if (wpe_signal_wr != WPE_SIGNAL_NONE && write(wpe_signal_wr, &wake, 1) < 0)
  ;
 errno = saved_errno;
}

/**
 * wpe_loop_signal_fd - The read end of the signal pipe.
 *
 * For a sleep outside the loop that a signal must end as well (a wait for
 * room on the output).  Its bytes are the loop's to empty.
 * Return: the descriptor, or a negative number when there is no pipe.
 */
int wpe_loop_signal_fd(void)
{
 return wpe_signal_rd;
}

/**
 * wpe_signal_collect - Add the signal pipe to the poll() set.
 * @pfd: the set, @n entries filled already.
 * Return: 1 when it was added, else 0.
 */
static int wpe_signal_collect(struct pollfd *pfd, int n)
{
 if (wpe_signal_rd == WPE_SIGNAL_NONE)
  return 0;
 pfd[n].fd = wpe_signal_rd;
 pfd[n].events = POLLIN;
 pfd[n].revents = 0;
 return 1;
}

/**
 * wpe_signal_serve - Empty the signal pipe after it woke the loop.
 *
 * The bytes only woke the sleep: the flag the handler set is what says what
 * happened.  Counted as work, so a wait asks its condition again.
 */
static void wpe_signal_serve(void)
{
 char buf[WPE_SIGNAL_DRAIN];

 while (read(wpe_signal_rd, buf, sizeof buf) > 0)
  ;
 wpe_loop_work++;
}

/**
 * wpe_fd_poll - Wait for an fd or a timer, then run what is ready.
 * @timeout_ms: the longest wait, or -1 for no bound other than the timers.
 *
 * The fds that woke run first, then every due timer.  With nothing
 * registered at all it returns at once; with only a timer it sleeps until
 * that timer, so a wait never spins.
 * Bytes queued for a child are written first, when its descriptor can take
 * them, so a callback that answers the child sends behind them; a child
 * that has taken none of them for WPE_FD_WRITE_STALL_MS is named last.
 * A call the loop owes (wpe_loop_owe) runs after the timers, once, and the
 * loop does not sleep while it is owed.
 * Return: the number of ready fds plus the timers that ran, the owed call
 * and the stall lines said, 0 when the wait ended with nothing to do, -1
 * when poll() failed (a signal: call again).
 */
int wpe_fd_poll(int timeout_ms)
{
 struct pollfd pfd[WPE_FD_MAX + WPE_FD_WRITERS_MAX + 1];
 int map[WPE_FD_MAX];
 int wmap[WPE_FD_WRITERS_MAX];
 int n, nw, ns, ready;
 wpe_fd_round round;

 n = wpe_fd_collect(pfd, map);
 nw = wpe_fd_collect_writers(pfd, n, wmap);
 if (n + nw == 0 && !wpe_timer_pending() && !wpe_loop_owed_pending())
  return 0;
 ns = wpe_signal_collect(pfd, n + nw);
 ready = wpe_fd_sleep(pfd, n + nw + ns, wpe_fd_poll_bound(timeout_ms), &round);
 if (ready < 0)
  return ready;
 wpe_fd_note_ready(pfd, map, n);
 wpe_fd_note_quiet(&round);
 if (ns && pfd[n + nw].revents)
  wpe_signal_serve();
 if (ready > 0)
 {
  wpe_loop_work_begin();
  wpe_fd_flush_ready(pfd + n, wmap, nw);
  wpe_loop_work_end();
  wpe_fd_run_ready(map, n);
 }
 ready += wpe_timer_run_due();
 ready += wpe_loop_owed_run();
 wpe_loop_work_begin();
 ready += wpe_fd_writers_say_due();
 wpe_loop_work_end();
 return ready;
}

/**
 * wpe_fd_has_work - Does the loop have anything to wait for?
 *
 * Return: non-zero when a descriptor or a writer is registered, a timer is
 * pending or a call is owed: the cases where wpe_fd_poll waits.
 */
static int wpe_fd_has_work(void)
{
 struct pollfd pfd[WPE_FD_MAX + WPE_FD_WRITERS_MAX];
 int map[WPE_FD_MAX];
 int wmap[WPE_FD_WRITERS_MAX];
 int n = wpe_fd_collect(pfd, map);
 int nw = wpe_fd_collect_writers(pfd, n, wmap);

 return n + nw != 0 || wpe_timer_pending() || wpe_loop_owed_pending();
}

/**
 * wpe_fd_poll_held - The wait of a button held down: like wpe_fd_poll, but
 * it never returns at once for want of anything to watch.
 * @bound_ms: the longest wait, or -1 for WPE_FD_POLL_MS.
 *
 * wpe_fd_poll returns at once with nothing registered (a unit test, the
 * start before the display registers).  A hold that waits through it would
 * then turn without sleeping and use a whole core; here it sleeps in the
 * loop's own poll with no descriptor, for the bound or WPE_FD_POLL_MS,
 * whichever is shorter, and then runs what became due.  A bound of 0 (a
 * repeat that is overdue) still runs one poll, so the end request is served
 * on every turn.
 * Return: as wpe_fd_poll.
 */
int wpe_fd_poll_held(int bound_ms)
{
 int wait = bound_ms;
 int ready;

 if (wpe_fd_has_work())
  return wpe_fd_poll(bound_ms);
 if (wait < 0 || wait > WPE_FD_POLL_MS)
  wait = WPE_FD_POLL_MS;
 ready = poll(NULL, 0, wait);
 if (ready < 0)
  return ready;
 ready = wpe_timer_run_due();
 ready += wpe_loop_owed_run();
 return ready;
}

/**
 * wpe_fd_readable_now - Can a read on this descriptor answer at once?
 * @fd: a descriptor, registered with the loop or not.
 *
 * Asked without waiting, so a code path that needs to know whether the
 * debugger or the terminal has already written something (a race check, an
 * end-of-input test) never stalls the editor and never reads what the loop
 * is about to serve.  A hang-up or an error counts as readable: the read
 * that follows reports the end.
 * A signal that interrupts the probe (a child ending) asks again, so the
 * answer is never "invalid" for a descriptor that is merely idle.
 * Return: WPE_FD_READABLE (1), WPE_FD_NOT_READABLE (0), or WPE_FD_INVALID
 * (-1) when the descriptor is closed or poll() failed.
 */
int wpe_fd_readable_now(int fd)
{
 struct pollfd pfd;
 int n;

 pfd.fd = fd;
 pfd.events = POLLIN;
 do
 {
  pfd.revents = 0;
  n = poll(&pfd, 1, 0);
 } while (n < 0 && errno == EINTR);
 if (n < 0)
  return WPE_FD_INVALID;
 if (pfd.revents & POLLNVAL)
  return WPE_FD_INVALID;
 if (pfd.revents & (POLLIN | POLLPRI | POLLHUP | POLLERR))
  return WPE_FD_READABLE;
 return WPE_FD_NOT_READABLE;
}

/* What fd_line_wait and fd_line_byte say to wpe_fd_read_line. */
#define FD_LINE_READY   0   /* a read will not wait */
#define FD_LINE_LATE    1   /* the deadline came */
#define FD_LINE_FAILED  2   /* poll failed; errno says why */
#define FD_LINE_GOT     1   /* one byte came */
#define FD_LINE_ENDED   0   /* end of file */
#define FD_LINE_BROKE   (-1) /* read failed; errno says why */
#define FD_LINE_AGAIN   2   /* nothing was there after all: poll again */

/**
 * fd_line_wait - Wait until a read on @fd will not block, or the deadline.
 * @fd: the descriptor; @start: when wpe_fd_read_line began; @deadline_ms:
 * how long it may take from then.
 *
 * Asked again when a signal interrupts it, with the time that is left, so a
 * storm of signals can neither end the wait early nor stretch it.  A closed
 * number is a failure at once (EBADF) instead of a poll that spins.
 * Return: FD_LINE_READY (data, end of file or an error is there to read),
 * FD_LINE_LATE or FD_LINE_FAILED.
 */
static int fd_line_wait(int fd, int64_t start, long deadline_ms)
{
 struct pollfd pfd;
 int64_t left;
 int n;

 for (;;)
 {
  left = deadline_ms - (wpe_clock_ms() - start);
  if (left < 0)
   left = 0;
  if (left > INT_MAX)
   left = INT_MAX;
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  n = poll(&pfd, 1, (int)left);
  if (n < 0 && errno == EINTR)
   continue;
  if (n < 0)
   return FD_LINE_FAILED;
  if (n > 0 && (pfd.revents & POLLNVAL))
  {
   errno = EBADF;
   return FD_LINE_FAILED;
  }
  if (n > 0)
   return FD_LINE_READY;
  if (wpe_clock_ms() - start >= deadline_ms)
   return FD_LINE_LATE;
 }
}

/**
 * fd_line_byte - Read one byte that fd_line_wait said is there.
 * @fd: the descriptor; @c: receives the byte.
 *
 * One byte, never more: what follows the line belongs to its own reader. A
 * read a signal interrupts is asked again, so the line is never ended by one.
 * Return: FD_LINE_GOT, FD_LINE_ENDED, FD_LINE_BROKE, or FD_LINE_AGAIN when a
 * non-blocking descriptor had nothing after all.
 */
static int fd_line_byte(int fd, char *c)
{
 ssize_t r;

 do
  r = read(fd, c, 1);
 while (r < 0 && errno == EINTR);
 if (r == 1)
  return FD_LINE_GOT;
 if (r == 0)
  return FD_LINE_ENDED;
 if (errno == EAGAIN || errno == EWOULDBLOCK)
  return FD_LINE_AGAIN;
 return FD_LINE_BROKE;
}

/**
 * fd_line_end - Close the answer of wpe_fd_read_line.
 * @out: the caller's buffer; @len: bytes kept in it; @answer: how it ended;
 * @taken: bytes consumed from the descriptor; @taken_out: caller's, or NULL.
 *
 * Only a whole line or what the writer sent before it closed is handed out:
 * a cut line, a late one or a failed read leaves @out empty, so a caller that
 * ignores the answer never uses a shorter name than the one sent.  errno is
 * left as the failing call set it.
 * Return: @answer.
 */
static int fd_line_end(char *out, size_t len, int answer, size_t taken,
                       size_t *taken_out)
{
 if (answer == WPE_FD_LINE_WHOLE || answer == WPE_FD_LINE_EOF)
  out[len] = '\0';
 else
  out[0] = '\0';
 if (taken_out)
  *taken_out = taken;
 return answer;
}

/**
 * wpe_fd_read_line - Read one line from a descriptor, whole or not at all,
 * within a deadline.
 * @fd: the descriptor; @out: receives the line; @n: its size; @delim: the
 * byte that ends the line (a NUL always does too); @deadline_ms: how long
 * the whole line may take, 0 meaning only what is there now; @taken: bytes
 * consumed from @fd, or NULL.
 *
 * The editor reads a name a helper writes (the terminal of a program being
 * debugged) in the middle of a start, so it cannot return to the loop for
 * it; this gives it the answer without a signal cutting the name short and
 * without a silent helper holding the editor for ever.  One byte a read,
 * after poll says one will not wait, so what follows the line stays for its
 * own reader and the deadline holds on a blocking descriptor too.  The
 * deadline is measured once, on the monotonic clock.  At most @n - 1 bytes
 * are kept: one more byte that is not the delimiter is CUT, and it is
 * consumed (@taken is @n).  Bytes without a delimiter are kept only at end of
 * file, where the writer itself ended.  The descriptor must have no other
 * reader: one that took the byte between the poll and the read would leave
 * this read to wait without the deadline on a blocking descriptor.
 * Return: WPE_FD_LINE_WHOLE, _CUT, _EOF, _DEADLINE, or _ERROR (errno says
 * why: EINVAL for @n == 0, no @out, or a negative deadline such as
 * WPE_WAIT_FOREVER, EBADF for a closed number).
 */
int wpe_fd_read_line(int fd, char *out, size_t n, int delim,
                     long deadline_ms, size_t *taken)
{
 int64_t start;
 size_t len = 0, count = 0;
 char c;
 int w, b;

 if (out == NULL || n == 0 || deadline_ms < 0)
 {
  errno = EINVAL;
  if (out != NULL && n > 0)
   out[0] = '\0';
  if (taken)
   *taken = 0;
  return WPE_FD_LINE_ERROR;
 }
 start = wpe_clock_ms();
 for (;;)
 {
  w = fd_line_wait(fd, start, deadline_ms);
  if (w == FD_LINE_LATE)
   return fd_line_end(out, len, WPE_FD_LINE_DEADLINE, count, taken);
  if (w == FD_LINE_FAILED)
   return fd_line_end(out, len, WPE_FD_LINE_ERROR, count, taken);
  b = fd_line_byte(fd, &c);
  if (b == FD_LINE_AGAIN)
   continue;
  if (b == FD_LINE_BROKE)
   return fd_line_end(out, len, WPE_FD_LINE_ERROR, count, taken);
  if (b == FD_LINE_ENDED)
   return fd_line_end(out, len, WPE_FD_LINE_EOF, count, taken);
  count++;
  if (c == (char)delim || c == '\0')
   return fd_line_end(out, len, WPE_FD_LINE_WHOLE, count, taken);
  if (len + 1 >= n)
   return fd_line_end(out, len, WPE_FD_LINE_CUT, count, taken);
  out[len++] = c;
 }
}

/* What the innermost wpe_fd_wait_for is waiting for, for a status line. */
static const char *wpe_wait_what = NULL;

/**
 * wpe_fd_waiting_for - Name the wait the editor is inside, if any.
 *
 * Return: the @what of the innermost wpe_fd_wait_for still running, or NULL
 * when none is.  A waiting line or a diagnostic can then say "waiting for
 * the clipboard" instead of leaving the user with a silent editor.
 */
const char *wpe_fd_waiting_for(void)
{
 return wpe_wait_what;
}

/* What wpe_wait_bound says once the deadline has come. */
#define WPE_WAIT_EXPIRED 0

/**
 * wpe_loop_has_sources - Could the loop run anything at all?
 *
 * A wait whose loop watches no descriptor and holds no timer could only
 * sleep: nothing could make its condition hold, so it ends at once and the
 * user is not kept waiting until a deadline for an answer that cannot come.
 * A call the loop owes is a source: it runs on the next pass and may make the
 * condition hold.
 */
static int wpe_loop_has_sources(void)
{
 int i;

 if (wpe_timer_pending() || wpe_fd_writers_waiting() ||
     wpe_loop_owed_pending())
  return 1;
 for (i = 0; i < WPE_FD_MAX; i++)
 {
  if (wpe_fd_watched(&fd_table[i]))
   return 1;
 }
 return 0;
}

/**
 * wpe_wait_bound - How long the loop may sleep inside a wait.
 * @start: when the wait began; @deadline_ms: its deadline, or
 * WPE_WAIT_FOREVER.
 *
 * The loop sleeps until something wakes it or the deadline comes, never in
 * slices, so a wait costs nothing while the user's editor is idle.
 * Return: WPE_POLL_FOREVER without a deadline, WPE_WAIT_EXPIRED once it has
 * come, else the milliseconds left.
 */
static int wpe_wait_bound(int64_t start, long deadline_ms)
{
 int64_t left;

 if (deadline_ms == WPE_WAIT_FOREVER)
  return WPE_POLL_FOREVER;
 left = deadline_ms - (wpe_clock_ms() - start);
 if (left <= WPE_WAIT_EXPIRED)
  return WPE_WAIT_EXPIRED;
 if (left > INT_MAX)
  return INT_MAX;
 return (int)left;
}

/**
 * wpe_wait_run - The body of wpe_fd_wait_for, without the naming.
 * @pred: the condition; @start: when the wait began; @deadline_ms: as there.
 *
 * The condition is asked again only after the loop has run a callback or a
 * timer, the only things that can change it.  A wake that ran nothing is a
 * key or a display event waiting on a descriptor no callback reads: the wait
 * hands it back so the caller's display can take it, instead of waking on
 * it again and again until the deadline.
 */
static int wpe_wait_run(wpe_wait_pred pred, int64_t start, long deadline_ms)
{
 unsigned long work_before;
 int bound, ready;

 for (;;)
 {
  if (pred())
   return WPE_WAIT_DONE;
  if (!wpe_loop_has_sources())
   return WPE_WAIT_TIMEOUT;
  bound = wpe_wait_bound(start, deadline_ms);
  if (bound == WPE_WAIT_EXPIRED)
   return WPE_WAIT_TIMEOUT;
  work_before = wpe_loop_work;
  ready = wpe_fd_poll(bound);
  if (ready > 0 && wpe_loop_work == work_before)
   return WPE_WAIT_INPUT;
 }
}

/**
 * wpe_fd_wait_for - Wait for a condition while the editor keeps serving
 * everything else.
 * @pred: non-zero ends the wait; it can only turn true from a callback or a
 * timer the loop runs, so it is asked once at the start and after each.
 * @deadline_ms: the longest wait, or WPE_WAIT_FOREVER.
 * @what: names the wait for wpe_fd_waiting_for().
 *
 * The one place code that must wait for something outside the loop (the
 * clipboard owner's answer, a handshake) does so: the wait sleeps in the
 * loop, so the build's output, the debugger and the timers are served
 * meanwhile, and nothing here reads a descriptor itself.  The user keeps an
 * editor that answers, a deadline always ends the wait, and a key typed
 * meanwhile comes back to the caller rather than being lost or spun on.
 * Return: WPE_WAIT_DONE when @pred held; WPE_WAIT_TIMEOUT when the deadline
 * came first, or at once when the loop has nothing that could make @pred
 * hold; WPE_WAIT_INPUT when a key or a display event waits for the caller's
 * own reader.
 */
int wpe_fd_wait_for(wpe_wait_pred pred, long deadline_ms, const char *what)
{
 const char *outer = wpe_wait_what;
 int64_t start = wpe_clock_ms();
 int result;

 wpe_wait_what = what;
 result = wpe_wait_run(pred, start, deadline_ms);
 wpe_wait_what = outer;
 return result;
}

/**
 * wpe_fd_mute_unread - Stop waking for every descriptor no callback reads.
 * @saved: receives what each was watched for, indexed as the table is
 * (WPE_FD_MAX entries), to give back to wpe_fd_unmute_unread.
 */
static void wpe_fd_mute_unread(int *saved)
{
 int i;

 for (i = 0; i < WPE_FD_MAX; i++)
 {
  saved[i] = -1;
  if (fd_table[i].active && !fd_table[i].callback)
   saved[i] = wpe_fd_mute(fd_table[i].fd);
 }
}

/** wpe_fd_unmute_unread - Watch again what wpe_fd_mute_unread silenced. */
static void wpe_fd_unmute_unread(const int *saved)
{
 int i;

 for (i = 0; i < WPE_FD_MAX; i++)
 {
  if (saved[i] >= 0 && fd_table[i].active)
   wpe_fd_unmute(fd_table[i].fd, saved[i]);
 }
}

/**
 * wpe_wait_left - What is left of a deadline.
 * @start: when the wait began; @deadline_ms: its deadline, or
 * WPE_WAIT_FOREVER.
 * Return: WPE_WAIT_FOREVER without a deadline, else the milliseconds left,
 * 0 once it has come.
 */
static long wpe_wait_left(int64_t start, long deadline_ms)
{
 int64_t left;

 if (deadline_ms == WPE_WAIT_FOREVER)
  return WPE_WAIT_FOREVER;
 left = deadline_ms - (wpe_clock_ms() - start);
 if (left < 0)
  return 0;
 return (long)left;
}

/**
 * wpe_fd_wait_serving - Wait on the loop for a command whose end the editor
 * needs before it goes on: one that has the editor's terminal or window, or
 * a short one whose answer it needs.
 * @pred: non-zero ends the wait; @what: names it for wpe_fd_waiting_for();
 * @quiet_fd: a descriptor the loop does not wake for meanwhile (the
 * console's keyboard, whose keys are the command's or wait for the editor),
 * or -1 for none;
 * @serve: called now and whenever the display has an event for the editor
 * (a repaint after another window covered it), or NULL when there is no
 * display to serve: every descriptor no callback reads is then left unread
 * for the wait, so a key that arrives stays queued and cannot wake the wait
 * again and again;
 * @deadline_ms: the longest wait, or WPE_WAIT_FOREVER for a command that
 * has the terminal or window, which the user ends.
 *
 * The one nested wait of the editor.  It serves everything else the loop
 * serves while it waits, and the display's events are answered, so a
 * window that was covered and uncovered, or resized, is drawn again at once.
 * Return: WPE_WAIT_DONE when @pred held; WPE_WAIT_TIMEOUT when the deadline
 * came, or the loop has nothing left that could make it hold.
 */
int wpe_fd_wait_serving(wpe_wait_pred pred, const char *what, int quiet_fd,
                        void (*serve)(void), long deadline_ms)
{
 int64_t start = wpe_clock_ms();
 int saved[WPE_FD_MAX];
 int events = wpe_fd_mute(quiet_fd);
 int result;

 if (serve)
  serve();
 else
  wpe_fd_mute_unread(saved);
 do
 {
  result = wpe_fd_wait_for(pred, wpe_wait_left(start, deadline_ms), what);
  if (result == WPE_WAIT_INPUT && serve)
   serve();
 } while (result == WPE_WAIT_INPUT);
 if (!serve)
  wpe_fd_unmute_unread(saved);
 wpe_fd_unmute(quiet_fd, events);
 return result;
}

/**
 * wpe_fd_forget_unread - Stop watching every descriptor no callback reads
 * (the keyboard, a display connection).
 *
 * At the editor's end nothing will read them again; left on the loop, a key
 * typed then would wake every wait at once without end.
 */
static void wpe_fd_forget_unread(void)
{
 int i;

 for (i = 0; i < fd_count; i++)
 {
  if (fd_table[i].active && !fd_table[i].callback)
   wpe_fd_del(fd_table[i].fd);
 }
}

/**
 * wpe_fd_end_wait - At the editor's end, keep the loop running until the
 * children it must not leave behind are gone.
 * @pred: non-zero once they are; @deadline_ms: the longest wait.
 *
 * A debug adapter told to end its program answers, exits and is reaped on
 * the loop's descriptors, timers and child watch, so a logout during a debug
 * session leaves no program behind.  The keyboard and the displays are no
 * longer read: the editor is ending, and the wait ends only on @pred or the
 * deadline, however many keys are typed meanwhile.  It is the editor's one
 * nested wait, for its end only (e_exit_teardown): a signal, an error box
 * or a closed window ends the editor from inside any dialog, and the end
 * never returns to the main loop.
 * Return: WPE_WAIT_DONE when @pred held, else WPE_WAIT_TIMEOUT.
 */
int wpe_fd_end_wait(wpe_wait_pred pred, long deadline_ms)
{
 wpe_fd_forget_unread();
 if (wpe_fd_wait_for(pred, deadline_ms, "the editor's children to end") ==
     WPE_WAIT_DONE)
  return WPE_WAIT_DONE;
 return WPE_WAIT_TIMEOUT;
}
