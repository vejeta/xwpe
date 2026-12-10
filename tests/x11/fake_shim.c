/* fake_shim.c -- a stand-in for the one platform difference of the macOS
 * window system layer, on a real X server.
 *
 * Under libx11-compat a new window size is not an event in a queue.  AppKit
 * runs a modal loop for the whole drag, that loop starts inside whichever
 * Xlib call pumped the platform's events (XPending, XFlush, XQueryPointer),
 * and the shim calls the editor's registered reflow hook from inside that
 * call.  A real libX11 never does this, so no row of the X11 suite could
 * meet the editor's answer to it.  This library, preloaded into the editor
 * by one row (LD_PRELOAD), gives the same call shape:
 *
 *  - it defines libx11CompatRegisterLiveResizeReflow, the weak symbol the
 *    editor registers its hook through, so the editor registers it;
 *  - it defines libx11CompatSetOptionAsMeta, which the editor calls once at
 *    start to say which Option keys act as Alt, and writes what it was told;
 *  - it wraps XPending, XFlush and XQueryPointer; when the row asks (the
 *    arm file named by XWPE_FAKE_SHIM_ARM) the wrapper calls the stored hook
 *    with the row's sizes from inside the call, and passes on to the real
 *    function afterwards;
 *  - it refuses a hook call from a wrapped call made inside the hook, as the
 *    shim does (pumpEventsSafe returns while the present frame is open);
 *  - it resizes the real window first, as the shim adopts the new size before
 *    it calls the hook, so the real ConfigureNotify that follows plays the
 *    shim's drag-end event of the same size;
 *  - it writes one line per step to the editor's trace file
 *    (XWPE_UI_TRACE), open, append, close, so the order of the lines is the
 *    order of the calls.
 *
 * It is a stand-in for WHICH CALL THE HOOK RUNS IN and what the editor does
 * there.  It is not one for AppKit's hold on the thread, for the coalesced
 * presents or for pixels.  The editor's own libX11 calls are looked up
 * through tests/interpose.h (WPE_REAL), the one place a test names the
 * function behind its hook.
 *
 * The arm file, one directive per line, read once and then removed:
 *
 *   window 0x<id>             the editor's window, resized before each tick
 *   on <Call> [queued <n>]    a group, fired the next time <Call> (XPending,
 *                             XFlush or XQueryPointer) is entered outside
 *                             the hook; with "queued n" the call first waits
 *                             until the display holds n events, so a key the
 *                             row sent behind the waking one is already
 *                             queued when the hook runs
 *   tick <w> <h>              one call of the hook with this pixel size
 *
 * Groups of one call fire in the order they were written, one per entry.
 * A file written later adds its groups to those not yet fired.  The row
 * keeps the editor's window out of the window manager's hands (an
 * override-redirect window), so the real resize is the size asked for and
 * its ConfigureNotify follows at once, in order.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../interpose.h"

/** The variable that names the arm file. */
#define FAKE_ARM_VAR "XWPE_FAKE_SHIM_ARM"
/** The editor's trace file, which the marks of this library go to. */
#define FAKE_TRACE_VAR "XWPE_UI_TRACE"
/** The most groups and ticks one arm file may hold. */
#define FAKE_MAX_GROUPS 16
#define FAKE_MAX_TICKS 16
/** The longest line of the arm file or of a mark. */
#define FAKE_LINE_MAX 256
/** The longest wait for the display to hold the events a group asks for. */
#define FAKE_QUEUE_WAIT_MS 10000
/** How long one look at the connection waits before the queue is counted again. */
#define FAKE_QUEUE_SLICE_MS 50

/** The wrapped calls, and what a group of the arm file may name. */
typedef enum
{
 FAKE_CALL_PENDING,
 FAKE_CALL_FLUSH,
 FAKE_CALL_POINTER,
 FAKE_CALL_COUNT
} FakeCall;

static const char *const fake_call_names[FAKE_CALL_COUNT] = {
 "XPending", "XFlush", "XQueryPointer"
};

typedef struct
{
 int w;
 int h;
} FakeTick;

typedef struct
{
 FakeCall call;
 int queued;                  /* events the display must hold first, or 0 */
 int ticks;
 FakeTick tick[FAKE_MAX_TICKS];
 int fired;
} FakeGroup;

static void (*fake_hook)(int, int);      /* the editor's registered reflow */
static FakeGroup fake_group[FAKE_MAX_GROUPS];
static int fake_groups;
static int fake_in_hook;                 /* a hook call is running now */
static Window fake_window;               /* the editor's window, or 0 */

/**
 * fake_trace - Write one mark to the editor's trace file.
 * @fmt: printf format of the line, without the newline.
 *
 * Opened, written in one write and closed, as the editor writes its own
 * lines, so the marks and the editor's lines are in the order they happened.
 */
static void fake_trace(const char *fmt, ...)
{
 const char *path = getenv(FAKE_TRACE_VAR);
 char line[FAKE_LINE_MAX];
 va_list ap;
 int n;
 int fd;

 if (path == NULL)
  return;
 va_start(ap, fmt);
 n = vsnprintf(line, sizeof line - 1, fmt, ap);
 va_end(ap);
 if (n < 0)
  return;
 if (n > (int)sizeof line - 2)
  n = (int)sizeof line - 2;
 line[n++] = '\n';
 fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0600);
 if (fd < 0)
  return;
 if (write(fd, line, (size_t)n) < 0)
  n = 0;
 close(fd);
}

/**
 * fake_call_named - Tell which wrapped call a word of the arm file names.
 * @word: the word.
 *
 * Return: the call, or FAKE_CALL_COUNT when the word names none.
 */
static FakeCall fake_call_named(const char *word)
{
 int i;

 for (i = 0; i < FAKE_CALL_COUNT; i++)
 {
  if (strcmp(word, fake_call_names[i]) == 0)
   return (FakeCall)i;
 }
 return FAKE_CALL_COUNT;
}

/**
 * fake_read_group - Start a group from an "on <Call> [queued <n>]" line.
 * @line: the line.
 *
 * Return: 1 when the line was a group directive (taken or refused), else 0.
 */
static int fake_read_group(const char *line)
{
 char word[FAKE_LINE_MAX];
 int queued = 0;
 FakeGroup *g;

 if (sscanf(line, "on %255s queued %d", word, &queued) < 1)
  return 0;
 if (fake_groups >= FAKE_MAX_GROUPS || fake_call_named(word) == FAKE_CALL_COUNT)
  return 1;
 g = &fake_group[fake_groups++];
 memset(g, 0, sizeof *g);
 g->call = fake_call_named(word);
 g->queued = queued;
 return 1;
}

/**
 * fake_read_tick - Add a tick to the newest group from a "tick <w> <h>" line.
 * @line: the line.
 */
static void fake_read_tick(const char *line)
{
 FakeGroup *g;
 int w;
 int h;

 if (sscanf(line, "tick %d %d", &w, &h) != 2 || fake_groups == 0)
  return;
 g = &fake_group[fake_groups - 1];
 if (g->ticks >= FAKE_MAX_TICKS)
  return;
 g->tick[g->ticks].w = w;
 g->tick[g->ticks].h = h;
 g->ticks++;
}

/**
 * fake_read_line - Take one directive of the arm file into the groups.
 * @line: the line, without its newline.
 */
static void fake_read_line(const char *line)
{
 unsigned long id;

 if (sscanf(line, "window %lx", &id) == 1)
  fake_window = (Window)id;
 else if (!fake_read_group(line))
  fake_read_tick(line);
}

/**
 * fake_read_arm - Take in the arm file when the row has written one.
 *
 * The file is removed after it is read, so its directives fire once and a
 * second entry into a wrapped call finds nothing new; a row that writes a
 * second file later adds its groups to the first's.
 */
static void fake_read_arm(void)
{
 const char *path = getenv(FAKE_ARM_VAR);
 char line[FAKE_LINE_MAX];
 FILE *fp;

 if (path == NULL)
  return;
 fp = fopen(path, "r");
 if (fp == NULL)
  return;
 while (fgets(line, sizeof line, fp) != NULL)
 {
  line[strcspn(line, "\n")] = '\0';
  fake_read_line(line);
 }
 fclose(fp);
 unlink(path);
 fake_trace("fake armed %d groups", fake_groups);
}

/**
 * fake_next_group - The next group that waits for a call.
 * @call: the wrapped call being entered.
 *
 * Return: the group, or NULL when none waits for this call.
 */
static FakeGroup *fake_next_group(FakeCall call)
{
 int i;

 for (i = 0; i < fake_groups; i++)
 {
  if (!fake_group[i].fired && fake_group[i].call == call)
   return &fake_group[i];
 }
 return NULL;
}

/**
 * fake_now_ms - The monotonic clock in milliseconds, for a deadline.
 */
static long fake_now_ms(void)
{
 struct timespec now;

 clock_gettime(CLOCK_MONOTONIC, &now);
 return now.tv_sec * 1000L + now.tv_nsec / 1000000L;
}

/**
 * fake_wait_for_queue - Wait until the display holds @want events.
 * @display: the editor's connection.
 * @want: how many events the group asks for.
 *
 * Xlib reads the socket into its queue only while the queue is empty
 * (XPending and XEventsQueued answer at once when one event is queued), so
 * a round trip (XSync) is what brings in a second event that arrived while
 * the first was queued.  The wait between two looks is on the connection
 * (poll), and it ends at the deadline when the events do not come, so a row
 * that sent too few fails on its own assertion and does not hang.
 */
static void fake_wait_for_queue(Display *display, int want)
{
 struct pollfd pfd;
 long started_ms = fake_now_ms();
 long deadline_ms = started_ms + FAKE_QUEUE_WAIT_MS;
 int held;

 pfd.fd = ConnectionNumber(display);
 pfd.events = POLLIN;
 XSync(display, False);
 while ((held = XEventsQueued(display, QueuedAlready)) < want &&
        fake_now_ms() < deadline_ms)
 {
  poll(&pfd, 1, FAKE_QUEUE_SLICE_MS);
  XSync(display, False);
 }
 fake_trace("fake queue holds %d after %ld ms", held, fake_now_ms() - started_ms);
}

/**
 * fake_resize_window - Give the real window the size the hook is told.
 * @display: the editor's connection.
 * @w: @h: the size.
 *
 * The shim adopts a new size before it calls the hook; the real server's
 * answer, a ConfigureNotify of that same size, then plays the shim's own
 * drag-end event.
 */
static void fake_resize_window(Display *display, int w, int h)
{
 if (fake_window == 0)
  return;
 XResizeWindow(display, fake_window, (unsigned int)w, (unsigned int)h);
 XSync(display, False);
}

/**
 * fake_call_hook - Call the editor's hook once from inside the wrapped call.
 * @display: the editor's connection.
 * @tick: the size.
 * @n: the number of the tick, for the mark.
 */
static void fake_call_hook(Display *display, const FakeTick *tick, int n)
{
 fake_resize_window(display, tick->w, tick->h);
 fake_trace("fake tick %d %dx%d", n, tick->w, tick->h);
 fake_in_hook = 1;
 fake_hook(tick->w, tick->h);
 fake_in_hook = 0;
 fake_trace("fake tick %d returned", n);
}

/**
 * fake_fire - Run the group that waits for the call being entered.
 * @call: the wrapped call.
 * @display: the editor's connection.
 *
 * What the user of a Mac gets from the original: the editor's hook runs
 * inside the call, between a "pump in" and a "pump out" mark, one hook call
 * per tick.  Nothing runs when no group waits, when no hook was registered,
 * or inside the hook itself.
 */
static void fake_fire(FakeCall call, Display *display)
{
 FakeGroup *g;
 int i;

 if (fake_in_hook || fake_hook == NULL)
  return;
 fake_read_arm();
 g = fake_next_group(call);
 if (g == NULL)
  return;
 g->fired = 1;
 fake_trace("fake pump in %s", fake_call_names[call]);
 if (g->queued > 0)
  fake_wait_for_queue(display, g->queued);
 for (i = 0; i < g->ticks; i++)
  fake_call_hook(display, &g->tick[i], i + 1);
 fake_trace("fake pump out %s", fake_call_names[call]);
}

/**
 * fake_refuse_nested - Say that a wrapped call made inside the hook did not
 * pump.
 * @call: the wrapped call.
 */
static void fake_refuse_nested(FakeCall call)
{
 if (fake_in_hook)
  fake_trace("fake nested %s did not pump", fake_call_names[call]);
}

/**
 * libx11CompatRegisterLiveResizeReflow - Receive the editor's hook.
 * @reflow: what the editor wants called with a live window size.
 *
 * The editor reaches this through a weak reference, which a preloaded
 * definition satisfies.  Nothing else registers a hook.
 */
void libx11CompatRegisterLiveResizeReflow(void (*reflow)(int, int))
{
 fake_hook = reflow;
 fake_trace("fake hook registered");
}

/**
 * libx11CompatSetOptionAsMeta - Receive which Option keys the editor wants as
 * Alt.
 * @sides: 1 for the left key, 2 for the right key, 3 for both, 0 for none.
 *
 * The editor reaches this through a weak reference at start, once, so a row
 * can tell that the call is made when the shim has it.  Only the call is
 * recorded: the stand-in has no Option key to give the meaning to.
 */
void libx11CompatSetOptionAsMeta(int sides)
{
 fake_trace("fake option as meta sides=%d", sides);
}

/** XPending - The key reader's look at the queue: a place the shim pumps. */
int XPending(Display *display)
{
 WPE_HOOK_GUARD(XPending);
 int (*real)(Display *) = WPE_REAL(XPending);

 fake_refuse_nested(FAKE_CALL_PENDING);
 fake_fire(FAKE_CALL_PENDING, display);
 return real(display);
}

/** XFlush - Every paint's flush and the idle wait's: a place the shim pumps. */
int XFlush(Display *display)
{
 WPE_HOOK_GUARD(XFlush);
 int (*real)(Display *) = WPE_REAL(XFlush);

 fake_refuse_nested(FAKE_CALL_FLUSH);
 fake_fire(FAKE_CALL_FLUSH, display);
 return real(display);
}

/** XQueryPointer - The desk repaint's pointer poll: a place the shim pumps. */
Bool XQueryPointer(Display *display, Window w, Window *root, Window *child,
                   int *root_x, int *root_y, int *win_x, int *win_y,
                   unsigned int *mask)
{
 WPE_HOOK_GUARD(XQueryPointer);
 Bool (*real)(Display *, Window, Window *, Window *, int *, int *, int *,
              int *, unsigned int *) = WPE_REAL(XQueryPointer);

 fake_refuse_nested(FAKE_CALL_POINTER);
 fake_fire(FAKE_CALL_POINTER, display);
 return real(display, w, root, child, root_x, root_y, win_x, win_y, mask);
}
