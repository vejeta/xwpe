/* we_unix.c                                             */
/* Copyright (C) 1993 Fred Kruse                          */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

#include "model.h"		/* exchange for D.S.  */
#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "we_listorder.h"
#include "we_buffer.h"
#include "we_cancel.h"
#include "we_contain.h"
#include "we_menus.h"
#include "we_layout.h"

#ifdef XWPE_DLL
#include <dlfcn.h>
#else
int WpeXtermInit(int *argc, char **argv);
int WpeTermInit(int *argc, char **argv);
#endif
#ifdef HAVE_WAYLAND
int WpeWaylandInit(int *argc, char **argv);
#endif
#ifdef HAVE_PANGO
void wpe_render_cairo_start_threads(void);
#endif

#include <termios.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <dirent.h>
#include <signal.h>
#include <pthread.h>
#include "we_platform.h"
#include <fcntl.h>
#include <unistd.h>
#include <locale.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
#ifndef TERMCAP
#ifndef DJGPP
#include<curses.h>
#endif
#endif

#include "edit.h"		/*   exchange for D.S.  */
#include "attrb.h"
#include "progr.h"
#include "we_fdloop.h"
#ifdef WPE_AI
#include "we_contain.h"
#include "we_ai.h"
#endif
#include "we_dap.h"
#include "we_startplan.h"
#include "we_rundir.h"
#include "we_keymap.h"
#include "we_fmt.h"
#include "we_fit.h"
#include "we_crash_say.h"
#include "we_thread.h"
#include "we_far.h"
#include "we_paint.h"
#include "we_shown.h"
#include "we_testseam.h"

#ifdef NOSYMLINKS
#define lstat(x,y)  stat(x,y)
#undef S_ISLNK
#define S_ISLNK(x)  0
#endif


/* e_lib_dir - the directory xwpe loads its data files from (syntax_def, the
   in-app help, the option file).  Normally the compiled-in LIBRARY_DIR (set by
   configure to the install prefix), but $XWPE_LIB overrides it so you can run
   straight from a build / source checkout without `make install` -- e.g.
   `XWPE_LIB=$(pwd) ./wpe foo.c` picks up the in-tree syntax_def. */
const char *e_lib_dir(void)
{
 const char *d = getenv("XWPE_LIB");
 return (d && *d) ? d : LIBRARY_DIR;
}

/* e_lib_file - resolve a data-file name under e_lib_dir(), falling back to
   "<name>_eng" when the bare name is missing.  The English defaults ship in
   the source tree with the "_eng" suffix (help.xwpe_eng, help.key_eng) and
   are renamed by `make install`; this fallback lets `wpe` run from a build
   tree (XWPE_LIB pointing at the checkout) without an install step, instead
   of silently rendering an empty Help window.  Returns a malloc'd path the
   caller must FREE -- the bare path even when neither variant exists, so
   the existing fopen()-failure error path is preserved. */
char *e_lib_file(const char *name)
{
 char *p = e_mkfilename((char *)e_lib_dir(), (char *)name);
 struct stat st;
 char *alt, *q;
 size_t n;

 if (!p || stat(p, &st) == 0)
  return p;
 n = strlen(name) + 5;                       /* + "_eng" + NUL */
 alt = MALLOC(n);
 if (!alt)
  return p;
 snprintf(alt, n, "%s_eng", name);
 q = e_mkfilename((char *)e_lib_dir(), alt);
 FREE(alt);
 if (q && stat(q, &st) == 0)
 {
  FREE(p);
  return q;
 }
 if (q)
  FREE(q);
 return p;
}

char e_we_sw = 0;
WpeGfxBackend e_gfx_backend = WPE_GFX_X11;

void WpeSignalUnknown(int sig);
static void wpe_crash_path_init(void);
static void wpe_crash_signals_take(void);
static void wpe_test_crash_arm(void);
void WpeSignalChild(int sig);
void WpeSignalTerm(int sig);
static void wpe_end_request_open(void);
static void WpeEndDeadline(int sig);

void (*WpeMouseChangeShape)(WpeMouseShape new_shape);
void (*WpeMouseRestoreShape)(void);
void (*WpeDisplayEnd)(void);
void (*WpeDisplayReleaseFromHandler)(void) = WpeNullFunction;
int (*fk_u_locate)(int x, int y);
int (*fk_u_cursor)(int x);
int (*fk_u_cursor_shown)(void);
int (*fk_u_putchar)(int c);
int (*u_bioskey)(void);
int (*e_frb_u_menue)(int sw, struct WpeBox *parent, FENSTER *f, int md);
COLOR (*e_s_u_clr)(int f, int b);
COLOR (*e_n_u_clr)(int fb);
void (*e_pr_u_col_kasten)(int xa, int ya, int x, int y, FENSTER *f, int sw);
int (*fk_mouse)(int g[]);
int (*fk_u_grab_pointer)(int on);
EHoldWake (*fk_u_hold_wait)(int bound_ms);
int (*e_u_refresh)(void);
int (*e_u_getch)(void);
int (*e_u_sys_ini)(void);
int (*e_u_sys_end)(void);
int (*e_u_system)(struct WpeStartPlan *plan);
int (*e_u_d_switch_out)(int sw);
int (*e_u_switch_screen)(int sw);
int (*e_u_deb_out)(struct FNST *f);
int (*e_u_key_take)(int want);
int (*e_u_take_resize)(void);
int (*e_u_handed_key)(void);
int (*e_u_type_ahead_drop)(int *pasted);
void (*e_u_type_ahead_settle)(void);
int (*e_u_typed_take)(int *key);
int (*e_u_typed_look)(int *key);
int (*e_u_half_key_ms)(void);
unsigned long (*e_u_key_hold)(int key);
int (*e_u_paste_given_back)(int state);
int (*e_u_paste_text_take)(unsigned char *out, int room);
int (*e_u_keys_read_ahead)(void);
int (*e_u_palette_rgb)(int idx, unsigned char rgb[3]) = e_palette_rgb_unknown;
void (*e_u_key_facts)(WpeKeyFacts *facts) = e_key_facts_unknown;
void (*e_u_serve_display)(void) = WpeNullFunction;
void (*e_u_focus_editor)(void) = WpeNullFunction;
void (*e_u_raise_editor)(void) = WpeNullFunction;
void (*e_u_screen_reset)(void);
int (*e_u_s_sys_end)(void);
int (*e_u_s_sys_ini)(void);
void (*e_u_setlastpic)(PIC *pic);
void (*e_u_repaint_resized)(void);

FARBE *u_fb, *x_fb;

char MCI, MCA, RD1, RD2, RD3, RD4, RD5, RD6, WBT;
char RE1, RE2, RE3, RE4, RE5, RE6;

/* The branches of the directory tree, in the order the tree asks for them:
   a folder on the way down with the next one below it, the last of them, the
   last with folders in it, a folder under the current one and the last of
   those.  Text, drawn by the one row writer like the names after it. */
static const char *const e_tree_branch_unicode[E_TREE_BRANCHES] = {
 "\xe2\x94\x94\xe2\x94\x80\xe2\x94\xac",   /* U+2514 U+2500 U+252C */
 "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80",   /* U+2514 U+2500 U+2500 */
 "\xe2\x94\x94\xe2\x94\xac\xe2\x94\x80",   /* U+2514 U+252C U+2500 */
 "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80",   /* U+251C U+2500 U+2500 */
 "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80"
};
static const char *const e_tree_branch_plain[E_TREE_BRANCHES] = {
 "+-+", "+--", "++-", "+--", "+--"
};

/**
 * e_tree_branch - The branch drawn before a folder of the tree.
 * @which: 0 to E_TREE_BRANCHES - 1, as WpeGraphicalDirTree asks.
 *
 * Lines and corners where the screen shows Unicode, as the frames of the
 * windows do, and + - where it does not.  Always three cells.
 */
const char *e_tree_branch(int which)
{
 if (wpe_shown_locale_is_utf8())
  return(e_tree_branch_unicode[which]);
 return(e_tree_branch_plain[which]);
}

/**
 * e_tree_name_at - Where the folder's name starts in a row of the tree.
 * @row: the row: blanks, a branch and the name; the first row has no branch.
 *
 * The one place that knows what a row of the tree begins with, so a name
 * dragged from the tree is the folder's and never the branch's.
 * Return: the byte of the name.
 */
int e_tree_name_at(const char *row)
{
 int at = 0, i;

 while (row[at] == ' ')
  at++;
 for (i = 0; i < E_TREE_BRANCHES; i++)
 {
  size_t n = strlen(e_tree_branch_unicode[i]);

  if (!strncmp(row + at, e_tree_branch_unicode[i], n))
   return(at + (int)n);
  n = strlen(e_tree_branch_plain[i]);
  if (!strncmp(row + at, e_tree_branch_plain[i], n))
   return(at + (int)n);
 }
 return(at);
}

int col_num = 0;
char *att_no;
struct termios otermio, ntermio, ttermio;
int cur_x = -1, cur_y = -1;
void *libxwpe;

PIC *e_X_l_pic = NULL;

void WpeNullFunction(void)
{
}

int WpeZeroFunction(void)
{
 return(0);
}

/**
 * e_palette_rgb_unknown - The palette of a display that has none of its own.
 *
 * A terminal paints with the colours the user configured in it, which the
 * editor cannot read, so the User Screen keeps the colours it would have
 * chosen anyway instead of matching them against a palette it would have to
 * invent.  Answers 0, "no fixed palette", for every index.
 */
int e_palette_rgb_unknown(int idx, unsigned char rgb[3])
{
 (void)idx;
 (void)rgb;
 return 0;
}

/**
 * e_key_facts_unknown - What a display that keeps no record of its keys says.
 * @facts: out, both lines empty.
 *
 * The key-codes view then tells the user the display reports no raw key.
 */
void e_key_facts_unknown(WpeKeyFacts *facts)
{
 facts->raw[0] = '\0';
 facts->protocol[0] = '\0';
}

#if !defined(NO_XWINDOWS)
/* e_pick_gfx_backend - choose the graphical backend for `xwpe` at startup.
   Honours an explicit XWPE_BACKEND=x11|wayland|auto override; with no override
   (or "auto") it prefers the native Wayland surface whenever the session
   exposes WAYLAND_DISPLAY, otherwise X11.  X11 also covers XWayland, so the
   user running `xwpe` on any desktop gets a window with no flag.  Console mode
   (`wpe`) never reaches here.  When xwpe was built without the Wayland backend
   this always returns X11; a forced "wayland" is then refused by
   e_gfx_start_x11(), never answered with a window on another display. */
static WpeGfxBackend e_pick_gfx_backend(void)
{
#ifdef HAVE_WAYLAND
 const char *force = getenv("XWPE_BACKEND");

 if (force && !strcmp(force, "wayland"))
  return WPE_GFX_WAYLAND;
 if (force && !strcmp(force, "x11"))
  return WPE_GFX_X11;
 /* "auto", empty, or anything else: detect from the session. */
 if (getenv("WAYLAND_DISPLAY"))
  return WPE_GFX_WAYLAND;
#endif
 return WPE_GFX_X11;
}

#define E_BACKEND_ENV "XWPE_BACKEND"
#define E_BACKEND_WAYLAND "wayland"
#define E_BACKEND_WAYLAND_REFUSED \
 "xwpe: XWPE_BACKEND=wayland but no Wayland compositor is reachable; " \
 "unset it or set XWPE_BACKEND=auto\n"

/**
 * e_gfx_wayland_forced - Tell whether the user insisted on the Wayland backend.
 *
 * True only when XWPE_BACKEND is exactly "wayland".  Unset, "auto", "x11" and
 * anything else keep the automatic choice.  The user benefits because a
 * session or a test that names Wayland is never silently moved to another
 * display server.
 */
static int e_gfx_wayland_forced(void)
{
 const char *force = getenv(E_BACKEND_ENV);

 return force != NULL && !strcmp(force, E_BACKEND_WAYLAND);
}

/**
 * e_gfx_start_x11 - Open the X11 window, unless Wayland was demanded.
 * @argc: argument count of the editor
 * @argv: arguments of the editor
 *
 * The one place a graphical start falls to X11.  When XWPE_BACKEND=wayland
 * the Wayland start failed (no compositor, or a build without it), so the
 * editor says so on stderr and ends with a non-zero status instead of
 * opening a window on whatever X display is around.  Otherwise it starts X11
 * as before, which is also the path XWayland sessions use.
 */
static void e_gfx_start_x11(int *argc, char **argv)
{
 if (e_gfx_wayland_forced())
 {
  fputs(E_BACKEND_WAYLAND_REFUSED, stderr);
  exit(EXIT_FAILURE);
 }
 e_gfx_backend = WPE_GFX_X11;
 WpeXtermInit(argc, argv);
}
#endif /* !NO_XWINDOWS */

/* The thread that runs the editor's loop, and the process it belongs to.
   The graphical libraries start threads of their own (Pango's font loader;
   SDL's under the macOS X11 shim), and the kernel hands a process-wide
   signal to any thread that does not block it.  The SIGCHLD handler keeps
   the end of the programs the editor started in tables that the loop reads
   with SIGCHLD blocked; that block only holds the signal off the thread
   that set it, so the handler must never do its work on another thread.
   wpe_main_pid stays 0 until the editor is set up. */
static pthread_t wpe_main_thread;
static pid_t wpe_main_pid;

/**
 * wpe_signal_main_thread_note - Remember which thread runs the editor.
 *
 * Called first thing at start-up, before any signal handler is installed
 * and before any library can start a thread, so every later signal can be
 * told apart: on the editor's thread or on a library's.
 */
static void wpe_signal_main_thread_note(void)
{
 wpe_main_thread = pthread_self();
 wpe_main_pid = getpid();
}

/**
 * wpe_signal_on_main_thread - In a signal handler: is this the editor's own
 * thread?
 *
 * A child forked from the editor (the jdb VM before it runs java) has one
 * thread and a new PID; the thread remembered above does not exist there,
 * so in a child the answer is always yes.  getpid and pthread_self are
 * async-signal-safe; pthread_equal is not on the POSIX list, but every
 * supported libc implements it as a plain comparison.
 * Return: 1 on the editor's thread (or before start-up noted it), else 0.
 */
static int wpe_signal_on_main_thread(void)
{
 if (wpe_main_pid == 0 || getpid() != wpe_main_pid)
  return(1);
 return(pthread_equal(pthread_self(), wpe_main_thread) != 0);
}

/**
 * wpe_signal_forward_to_main - In a signal handler running on a library's
 * thread: hand the signal to the editor's thread instead.
 * @sig: the signal.
 *
 * The signal is then delivered on the editor's thread, at once or, while
 * that thread holds it blocked (the moment a child is forked and put on
 * the watch list), as soon as it unblocks it.  So a program that ends at
 * any moment is recorded once, by the editor's thread, and the user still
 * sees how it ended.
 *
 * pthread_kill is async-signal-safe since POSIX.1-2008 TC1.  On macOS and
 * NetBSD it may take the library's thread-list lock when the target is
 * another thread, so a library thread interrupted while holding that lock
 * could stall here; this is why wpe_library_threads_start keeps the known
 * library threads from taking SIGCHLD at all.
 */
static void wpe_signal_forward_to_main(int sig)
{
 (void)pthread_kill(wpe_main_thread, sig);
}

/**
 * wpe_library_threads_start - Let the graphical libraries start their
 * threads now, with SIGCHLD blocked, so the threads keep it blocked.
 *
 * A thread starts with the signal mask of the thread that created it, so
 * every thread made here never takes SIGCHLD at all, and the editor's own
 * thread is the only one the kernel can hand it to.  Done before the
 * window opens, when no program the editor runs has been forked yet; a
 * thread a library starts later is covered by wpe_signal_forward_to_main.
 */
#ifndef NO_XWINDOWS
static void wpe_library_threads_start(void)
{
#ifdef HAVE_PANGO
 sigset_t saved;

 WpeChildSignalBlock(&saved);
 wpe_render_cairo_start_threads();
 WpeChildSignalRestore(&saved);
#endif
}
#endif

/**
 * wpe_child_say_on_status_row - Where the children's owner and the loop's
 * writer speak: the status row of the window on top, so the user reads why
 * a program did not start, that one did not end, or that one stopped
 * reading its input.  Said while a box or a command the editor waits for
 * has the screen, the line waits for it and is kept until the next key.
 * @line: the line.
 */
static void wpe_child_say_on_status_row(const char *line)
{
 wpe_paint_trace_say(line);
 if (WpeEditor == NULL || WpeEditor->mxedt < 0)
  return;
 e_status_say_when_free(line);
}

/**
 * wpe_start_trace - Where the children's and the start plans' trace lines go.
 * @line: the line.
 *
 * With XWPE_UI_TRACE set, a test reads which starts came from a start plan,
 * which were judged how, and which removal outside a folder was dropped.
 */
static void wpe_start_trace(const char *line)
{
 wpe_ui_trace("%s", line);
}

#ifdef WPE_AI
#define E_CONTAIN_PROBE_WHAT "the sandbox probe"

/**
 * e_contain_probe_start - Start the editor's own probe mode beside the editor, under a plan of its own.
 * @argv, @max, @done, @data: as wpe_contain_probe_start_set.
 */
static int e_contain_probe_start(char *const argv[], size_t max,
                                 void (*done)(void *data, int status, const char *out, size_t len),
                                 void *data)
{
 return wpe_startplan_capture_async(WPE_START_PROBE, E_CONTAIN_PROBE_WHAT, argv, max, done, data);
}
#endif

/**
 * e_ini_children - Make the editor ready to start programs and to be told
 * when they end.
 *
 * Done before the display is opened: the graphical editor asks the desktop
 * for its font while it starts, a command the editor waits for, and a
 * command's end is only ever told by the SIGCHLD handler through the wake
 * pipe.  The pipe exists before the handler can write to it.
 */
static void e_ini_children(void)
{
#ifdef WPE_AI
 wpe_contain_probe_start_set(e_contain_probe_start);
#endif
 WpeChildWakeOpen();
 wpe_child_say_set(wpe_child_say_on_status_row);
 wpe_child_say_over_set(e_status_take_back);
 wpe_child_trace_set(wpe_start_trace);
 wpe_startplan_trace_set(wpe_start_trace);
 wpe_fd_write_say_set(wpe_child_say_on_status_row);
 wpe_child_sigchld_install(WpeSignalChild);
}

/**
 * e_ini_probe_mode - Make the editor started in its probe mode ready to start programs and be told of their end.
 *
 * The probe starts bubblewrap, pasta and the rest and waits for each: the owner of children needs
 * its wake pipe and its signal handler, and nothing of the display, the status row or the trace.
 */
void e_ini_probe_mode(void)
{
 WpeChildWakeOpen();
 wpe_child_sigchld_install(WpeSignalChild);
}

/**
 * e_capture_quiet_fd - While the editor waits for a short command: the
 * console's keyboard, whose keys stay queued for the editor; none for a
 * window, whose keys arrive with its other events.
 */
static int e_capture_quiet_fd(void)
{
 if (WpeIsXwin())
  return(-1);
 return(e_t_keyboard_fd());
}

/**
 * e_capture_serve_display - While the editor waits for a short command:
 * answer the window's repaint and resize events, keys and clicks left
 * queued.
 */
static void e_capture_serve_display(void)
{
 (*e_u_serve_display)();
}

/**
 * e_capture_cancel_asked - While the editor waits for a short command: did
 * the user press Esc in the window?  The Esc is taken; the keys typed
 * before it stay queued for the editor.
 */
static int e_capture_cancel_asked(void)
{
 return(wpe_paint_take_key(WPE_ESC) == WPE_ESC);
}

/**
 * e_ini_children_display - Once the display is open: serve it while the
 * editor waits for a short command (the print command, a manual page, an
 * unpack), so a window covered or resized meanwhile is drawn again at once
 * and Esc ends the command.  The console's keyboard waits for the editor
 * meanwhile, as it always has.
 */
static void e_ini_children_display(void)
{
 if (WpeIsXwin())
  wpe_child_capture_display_set(e_capture_quiet_fd, e_capture_serve_display,
                                e_capture_cancel_asked);
 else
  wpe_child_capture_display_set(e_capture_quiet_fd, NULL, NULL);
}

int e_ini_unix(int *argc, char **argv)
{
 extern OPT opt[];
 int i, debug;
 struct sigaction act;
 int (*initfunc)(int *argc, char **argv);

 wpe_signal_main_thread_note();
 setlocale(LC_ALL, "");
 tcgetattr(0, &otermio);
 /* Arm the SIGTERM/SIGHUP handler HERE -- before WpeTermInit() below, whose
    e_t_initscr() ends in tcsetattr(0, TCSADRAIN, ...) and can BLOCK until the
    pty's output buffer drains.  If the handler were installed only after that
    (as it used to be), a `kill PID` arriving while init blocks would take the
    default disposition and leave the controlling terminal in raw mode with
    mouse tracking still on.  Until the editor has opened its windows there is
    nothing to save, so the handler ends the editor at once, restoring the
    terminal from `otermio` (read just above); afterwards it asks the editor's
    loop to save the unsaved windows and end.  (Crash signals are installed
    lower down; they have no such ordering dependency.  SIGCHLD is installed
    next, before the display opens, because opening it runs a command.)  The
    pipe that carries the request to the loop exists before the handler can
    write to it. */
 wpe_end_request_open();
 act.sa_handler = WpeSignalTerm;
 sigfillset(&act.sa_mask);
 act.sa_flags = 0;
 sigaction(SIGTERM, &act, NULL);
#ifdef SIGHUP
 sigaction(SIGHUP, &act, NULL);
#endif
 act.sa_handler = WpeEndDeadline;    /* the clock of an end request nobody served */
 sigaction(SIGALRM, &act, NULL);
 e_ini_children();
 u_fb = NULL;
 x_fb = NULL;
 debug = 0;
 for (i = 1; i < *argc; i++)
 {
  if (strcmp("--debug", argv[i]) == 0)
  {
   debug = 1;
  }
 }
 for (i = strlen(argv[0])-1; i >= 0 && *(argv[0] + i) != DIRC; i--)
  ;
#ifndef NO_XWINDOWS
 if (*(argv[0]+i+1) == 'x')
  e_we_sw = 1;
 else
  e_we_sw = 0;
#endif
#ifdef PROG
 if (!strncmp("wpe", (argv[0] + i + e_we_sw + 1), 3))
  e_we_sw |= 2;
#endif
#ifdef XWPE_DLL
 if (WpeIsXwin())
 {
  libxwpe = dlopen(LIBRARY_DIR"/libxwpe-x11.so", RTLD_NOW);
 }
 else
 {
  libxwpe = dlopen(LIBRARY_DIR"/libxwpe-term.so",RTLD_NOW);
 }
 if (!libxwpe)
 {
  printf("%s\n", dlerror());
  exit(0);
 }
 initfunc = dlsym(libxwpe, "WpeDllInit");
 if (initfunc)
 {
  (*initfunc)(argc, argv);
 }
 else
 {
  printf("%s\n", dlerror());
  exit(0);
 }
#else
#ifndef NO_XWINDOWS
 if (WpeIsXwin())
 {
  wpe_library_threads_start();
  e_gfx_backend = e_pick_gfx_backend();
#ifdef HAVE_WAYLAND
  /* Native Wayland first; if no compositor is reachable (or the native
     backend is not yet up for this build), WpeWaylandInit() returns non-zero
     and we fall back to X11 -- which transparently uses XWayland on a Wayland
     session -- unless XWPE_BACKEND=wayland demanded it, which ends the start
     with an error (e_gfx_start_x11). */
  if (e_gfx_backend == WPE_GFX_WAYLAND && WpeWaylandInit(argc, argv) == 0)
   ;
  else
   e_gfx_start_x11(argc, argv);
#else
  e_gfx_start_x11(argc, argv);
#endif
 }
 else
#endif
 {
  WpeTermInit(argc, argv);
 }
#endif
 e_ini_children_display();
 wpe_test_crash_arm();
 e_menu_bar_from_heads(wpe_menu_bar_composition(WpeIsProg() != 0));

 /* Unknown error signal handling */
 wpe_crash_path_init();
 if (!debug)
  wpe_crash_signals_take();
 /* Ignore SIGINT */
 sigfillset(&act.sa_mask);
 act.sa_flags = 0;
 act.sa_handler = SIG_IGN;
 sigaction(SIGINT, &act, NULL);
 /* Ignore SIGPIPE process-wide: writes to a child that has exited (a crashed
    or fake LSP server, a debugger that quit) return -1 with errno=EPIPE,
    which the loop's writer reports as the child's input closed (the fd loop
    reaps the dead session).  Without this xwpe gets SIGPIPE-killed -- on
    macOS the default action is termination, which made
    test_dead_server_does_not_spin show up as the editor itself dying
    instead of cleanly tearing the session down. */
 sigaction(SIGPIPE, &act, NULL);
 return(*argc);
}

int e_abs_refr()
{
 wpe_grid_forget_shown();
 return(0);
}

void e_refresh_area(int x, int y, int width, int height)
{
 int i,j;

 /* The area of a window larger than a small screen reaches outside it. */
 for (j = 0; j < height; j++)
  for (i = 0; i < width; i++)
   if (SCHIRM_INBOUNDS(x+i, y+j))
    memset(&altschirm[(y+j) * MAXSCOL + (x+i)], 0, sizeof(SCREENCELL));
}

/**
 * e_tast_sim - The code for ESC followed by one byte (an Alt chord).
 * @c: the byte.
 *
 * The table of Alt chords is the key owner's (wpe_alt_key_code); the terminal
 * and the menus ask it through here.
 * Return: the code, or 0 when the byte is no Alt chord.
 */
int e_tast_sim(int c)
{
 return(wpe_alt_key_code(c));
}

/* Every child the editor started leads a group or a session of its own, so a
   signal that ends the editor does not reach it: the handlers below end
   them all (wpe_child_end_from_handler), as a crash, a SIGTERM or a closed
   terminal would otherwise leave a build, a debugger or a server running
   unseen. */

/**
 * wpe_end_children_from_handler - From a handler: end the editor's
 * children, unless this is a child forked from the editor that has not run
 * its program yet (the table is the editor's, and its children are not this
 * process's to end).  Async-signal-safe.
 */
static void wpe_end_children_from_handler(void)
{
 if (wpe_main_pid != 0 && getpid() != wpe_main_pid)
  return;
 wpe_child_end_from_handler();
}

/** The permissions of the state folder the crash file goes in, and of the
    crash file: the user's alone. */
#define WPE_CRASH_DIR_MODE  0700
#define WPE_CRASH_FILE_MODE 0600
/** The room for the process number in the crash file's name. */
#define WPE_CRASH_NAME_ROOM 64
/** The room for one line of the crash file, and the frames of its trace. */
#define WPE_CRASH_LINE_ROOM 256
#define WPE_CRASH_FRAMES    32
/** Seconds the crash handler gets before the editor ends without the rest. */
#define WPE_CRASH_DEADLINE_S 3
/** Seconds the child that writes the crash file gets for a slow folder. */
#define WPE_CRASH_FILE_S 60
/** Where a crash file goes when no state folder is known. */
#define WPE_CRASH_FALLBACK_DIR "/tmp"

static char wpe_crash_dir[WPE_PATH_SIZE];    /* the state folder, or "" when none is known */
static char wpe_crash_file[WPE_PATH_SIZE];   /* the crash file's name, one per process */

/**
 * wpe_crash_path_init - Decide, once at start, where this process's crash
 * file goes.
 *
 * What the user gets: a crash leaves "crash-<pid>.txt" in the editor's state
 * folder ($XDG_STATE_HOME/xwpe or ~/.local/state/xwpe), one file per process,
 * never a fixed name in /tmp that another user could have planted a link at.
 * With no usable state folder it is "/tmp/xwpe-crash-<pid>.txt".  Nothing is
 * made here: the folder is made only if a crash happens, so a run that does
 * not crash leaves nothing behind.
 */
static void wpe_crash_path_init(void)
{
 char name[WPE_CRASH_NAME_ROOM];
#if WPE_HAS_BACKTRACE
 void *first[1];

 /* The first call loads the unwinder, which allocates: from the handler
    that waits for ever when the crash left the heap's lock held. */
 (void)backtrace(first, 1);
#endif

 wpe_crash_dir[0] = '\0';
 if (wpe_state_dir(wpe_crash_dir, sizeof wpe_crash_dir) == 0)
 {
  snprintf(name, sizeof name, "crash-%ld.txt", (long)getpid());
  if (wpe_path_join(wpe_crash_file, sizeof wpe_crash_file, wpe_crash_dir, name) == 0)
   return;
  wpe_crash_dir[0] = '\0';
 }
 snprintf(wpe_crash_file, sizeof wpe_crash_file, "%s/xwpe-crash-%ld.txt", WPE_CRASH_FALLBACK_DIR,
          (long)getpid());
}

/**
 * wpe_crash_dir_make - Make the crash file's folder, if it is not there, and
 * judge it.
 * Return: 0 when the crash file may go there, -1 when it may not.
 *
 * Called from the crash handler, so only calls a signal handler may make
 * (mkdir, open, fstat).  The folder is judged as every other folder of the
 * editor's own is: a link at the state folder is followed (a state folder
 * kept in a dotfiles tree is the user's choice) and the folder it leads to
 * must be the user's and not writable by others, else the crash file is not
 * written there.  It refuses such a folder, where the other features make it
 * private: a signal handler does no more than it must.
 */
static int wpe_crash_dir_make(void)
{
 char path[WPE_PATH_SIZE];
 struct stat st;
 char *p, end;
 int fd, judged;

 if (wpe_crash_dir[0] == '\0')
  return(0);
 memcpy(path, wpe_crash_dir, strlen(wpe_crash_dir) + 1);
 for (p = path + 1;; p++)
 {
  if (*p != '/' && *p != '\0')
   continue;
  end = *p;
  *p = '\0';
  mkdir(path, WPE_CRASH_DIR_MODE);
  *p = end;
  if (end == '\0')
   break;
 }
 fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0)
  return(-1);
 judged = fstat(fd, &st) == 0 && wpe_own_dir_mine_alone(&st);
 close(fd);
 return(judged ? 0 : -1);
}

/**
 * wpe_crash_file_open - Open this process's crash file, new.
 * Return: the descriptor, or -1 (the file is then not written).
 *
 * Made with O_EXCL and O_NOFOLLOW under a name of its own, so it is never
 * written through a link planted at the name and never over another file; a
 * name that is already there (a reused process number) is left alone.
 */
static int wpe_crash_file_open(void)
{
 if (wpe_crash_dir_make() != 0)
  return(-1);
 return(open(wpe_crash_file, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
             WPE_CRASH_FILE_MODE));
}

/* The crashes a test asks for with XWPE_TEST_CRASH (we_testseam.h). */

/** The key that sets off a crash a test asked for. */
#define WPE_TEST_CRASH_KEY '~'
/** The block whose neighbour is damaged: too large for the C library's lists of
    small blocks, so freeing it looks at the neighbour under the heap's lock. */
#define WPE_TEST_CRASH_BLOCK 0x1000
/** The C library keeps freed small blocks by size, outside its lock: taken
    out before the damage, so that whatever allocates after it needs the lock. */
#define WPE_TEST_CRASH_DRAIN_TO   0x1000
#define WPE_TEST_CRASH_DRAIN_STEP 16
#define WPE_TEST_CRASH_DRAIN_EACH 64

static int (*wpe_test_crash_getch)(void);   /* the display's own key read */

/**
 * wpe_test_crash_fault - Write through a null pointer.
 */
WPE_UNSANITIZED static void wpe_test_crash_fault(void)
{
 static int *volatile nowhere;   /* read at run time: the compiler cannot know it is null */

 *nowhere = 1;
}

#if WPE_HAS_GLIBC_HEAP   /* what only the damage below needs */
/**
 * wpe_test_crash_heap_drain - Use up the small blocks the C library has at
 * hand, never giving them back.
 */
static void wpe_test_crash_heap_drain(void)
{
 static void *volatile kept;
 size_t size;
 int i;

 for (size = WPE_TEST_CRASH_DRAIN_STEP; size <= WPE_TEST_CRASH_DRAIN_TO; size += WPE_TEST_CRASH_DRAIN_STEP)
  for (i = 0; i < WPE_TEST_CRASH_DRAIN_EACH; i++)
   kept = malloc(size);
 (void)kept;
}

/**
 * wpe_test_crash_wait_for_ever - A thread with nothing to do: the C library
 * takes its heap locks only in a process with more than one thread.
 */
static void *wpe_test_crash_wait_for_ever(void *unused)
{
 (void)unused;
 for (;;)
  pause();
}
#endif

/**
 * wpe_test_crash_heap -Damage the heap so the C library ends the editor from
 * inside free(), with its own lock held, as a stray write in the editor would.
 * Without the GNU library the editor aborts, which shows the same file.
 */
static void wpe_test_crash_heap(void)
{
#if WPE_HAS_GLIBC_HEAP
 char *volatile block = malloc(WPE_TEST_CRASH_BLOCK);

 if (block != NULL)
 {
  size_t length = ((size_t *)(void *)block)[-1] & ~(size_t)7;   /* the library's size of the block */
  pthread_t idle;

  if (wpe_thread_start(&idle, 1, wpe_test_crash_wait_for_ever, NULL) != 0)
   abort();
  wpe_test_crash_heap_drain();
  ((size_t *)(void *)(block + length))[-1] = 1;   /* the neighbour's size: smaller than any block */
  free(block);
 }
#endif
 abort();
}

/**
 * wpe_test_crash_stack - Call itself until the stack is used up.
 */
static int wpe_test_crash_stack(int depth)
{
 volatile char frame[4096];

 frame[0] = (char)depth;
 if (depth < 0)
  return(0);
 return(wpe_test_crash_stack(depth + 1) + frame[0]);
}

/** wpe_test_crash_in_thread - What a second thread of the crash a test asked
    for does: fault, or use up its stack. */
static void *wpe_test_crash_in_thread(void *unused)
{
 (void)unused;
 if (wpe_test_crash() == WPE_TEST_CRASH_THREAD_STACK)
  (void)wpe_test_crash_stack(0);
 wpe_test_crash_fault();
 return NULL;
}

/**
 * wpe_test_crash_thread - Crash on a second thread, started as the editor
 * starts its own.
 */
static void wpe_test_crash_thread(void)
{
 pthread_t thread;

 if (wpe_thread_start(&thread, 0, wpe_test_crash_in_thread, NULL) != 0)
  abort();
 pthread_join(thread, NULL);
}

/**
 * wpe_test_crash_key - The display's key read, with the crash a test asked for
 * at its key.
 */
static int wpe_test_crash_key(void)
{
 int key = (*wpe_test_crash_getch)();

 if (key != WPE_TEST_CRASH_KEY)
  return(key);
 if (wpe_test_crash() == WPE_TEST_CRASH_HEAP)
  wpe_test_crash_heap();
 if (wpe_test_crash() == WPE_TEST_CRASH_STACK)
  return(wpe_test_crash_stack(0));
 if (wpe_test_crash() == WPE_TEST_CRASH_THREAD
     || wpe_test_crash() == WPE_TEST_CRASH_THREAD_STACK)
  wpe_test_crash_thread();
 raise(SIGSEGV);
 return(key);
}

/**
 * wpe_test_crash_arm - Once the display is up: put the crash a test asked for
 * behind its key.  "1" is the terminal's own (we_term.c).
 */
static void wpe_test_crash_arm(void)
{
 if (wpe_test_crash() <= WPE_TEST_CRASH_RAISE)
  return;
 wpe_test_crash_getch = e_u_getch;
 e_u_getch = wpe_test_crash_key;
}

/**
 * wpe_test_crash_in_handler - The part of a crash a test asked for that
 * happens in the crash handler: a second fault, or a call that never returns.
 */
static void wpe_test_crash_in_handler(void)
{
 if (wpe_test_crash() == WPE_TEST_CRASH_NESTED)
  wpe_test_crash_fault();
 while (wpe_test_crash() == WPE_TEST_CRASH_HANG)
  pause();
}

static void wpe_crash_deadline_arm(void);

/* 1 in the child that writes the crash file: its bound is the folder's, not the editor's. */
static volatile sig_atomic_t wpe_crash_filing_alone;

/**
 * wpe_crash_deadline_fatal - Bound a call that may sleep in the kernel where
 * no handler gets it out: the alarm then ends the process.
 *
 * What the user gets: a crash leaves no process behind when the folder its
 * crash file goes to stays silent.  One case is left to the kernel: a request
 * the mount has taken and never answers cannot be given up, not even by a
 * fatal signal, and the process ends when the mount goes away.
 */
static void wpe_crash_deadline_fatal(void)
{
 signal(SIGALRM, SIG_DFL);
 alarm(wpe_crash_filing_alone ? WPE_CRASH_FILE_S : WPE_CRASH_DEADLINE_S);
}

/**
 * wpe_crash_file_write - Write what is known of a crash: the signal, the
 * calls that led to it and the size of the screen.  Only calls a signal
 * handler may make, and backtrace(), which wpe_crash_path_init made ready.
 * Return: 0 when the file is whole, -1 when it is not there or was cut short.
 */
static int wpe_crash_file_write(int sig)
{
 char line[WPE_CRASH_LINE_ROOM];
 size_t at;
 int fd;
 int writing;                  /* 0 once a write failed: the file ends at a whole line */
#if WPE_HAS_BACKTRACE
 void *bt[WPE_CRASH_FRAMES];
 int n;
#endif

 wpe_crash_deadline_fatal();   /* the state folder may be on a mount that died */
 fd = wpe_crash_file_open();
 if (fd < 0)
  return(-1);
 at = wpe_crash_add(line, sizeof line, 0, "CRASH: signal ");
 at = wpe_crash_add_number(line, sizeof line, at, sig);
 (void)wpe_crash_add(line, sizeof line, at, "\n");
 writing = (wpe_crash_say(fd, line) == 0);
 wpe_crash_deadline_arm();
 wpe_test_crash_in_handler();
#if WPE_HAS_BACKTRACE
 n = backtrace(bt, WPE_CRASH_FRAMES);
 if (writing)
  backtrace_symbols_fd(bt, n, fd);
#else
 /* No backtrace on this system: the crash file names the signal only. */
 if (writing)
  writing = (wpe_crash_say(fd, "no backtrace on this system\n") == 0);
#endif
 at = wpe_crash_add(line, sizeof line, 0, "MAXSLNS=");
 at = wpe_crash_add_number(line, sizeof line, at, MAXSLNS);
 at = wpe_crash_add(line, sizeof line, at, " MAXSCOL=");
 at = wpe_crash_add_number(line, sizeof line, at, MAXSCOL);
 (void)wpe_crash_add(line, sizeof line, at, "\n");
 if (writing)
  writing = (wpe_crash_say(fd, line) == 0);
 if (close(fd) != 0)
  writing = 0;
 return(writing ? 0 : -1);
}

#if WPE_HAS_ASYNC_FORK
/**
 * wpe_crash_file_alone - In the child: write the crash file, holding no
 * terminal and no display, and end.  How it ends says whether the file is whole.
 */
static void wpe_crash_file_alone(int sig)
{
 int left;

 wpe_crash_filing_alone = 1;
 setsid();                     /* a terminal that closes does not reach it */
 wpe_child_close_from(0);
 left = wpe_crash_file_write(sig);
 _exit(left == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
#endif

/** What became of the crash file, as far as the editor waits for it. */
enum { WPE_CRASH_FILE_UNDER_WAY, WPE_CRASH_FILE_WHOLE, WPE_CRASH_FILE_NOT_WHOLE };
static volatile sig_atomic_t wpe_crash_file_is = WPE_CRASH_FILE_UNDER_WAY;

/**
 * wpe_crash_file_leave - Leave the crash file without the editor waiting on its
 * folder.
 *
 * What the user gets: the shell is back within seconds however dead the folder
 * is, where a call of the editor's own could not be interrupted, and a folder
 * that is only slow still gets the whole file.  A child writes it and the
 * editor waits for the child no longer than the deadline the caller armed.
 * With no _Fork, or no child to be had, the editor writes it itself.
 */
static void wpe_crash_file_leave(int sig)
{
#if WPE_HAS_ASYNC_FORK
 pid_t pid = _Fork();
 pid_t ended;
 int how;

 if (pid == 0)
  wpe_crash_file_alone(sig);
 if (pid > 0)
 {
  do
   ended = waitpid(pid, &how, 0);
  while (ended < 0 && errno == EINTR);
  if (ended != pid)
   return;
  if (WIFEXITED(how) && WEXITSTATUS(how) == EXIT_SUCCESS)
   wpe_crash_file_is = WPE_CRASH_FILE_WHOLE;
  else
   wpe_crash_file_is = WPE_CRASH_FILE_NOT_WHOLE;
  return;
 }
#endif
 if (wpe_crash_file_write(sig) == 0)
  wpe_crash_file_is = WPE_CRASH_FILE_WHOLE;
 else
  wpe_crash_file_is = WPE_CRASH_FILE_NOT_WHOLE;
}

/**
 * wpe_crash_tell - Say on the shell's screen that the editor crashed and where
 * its crash file is, or that there is none to be had.
 *
 * What the user gets: the name of the file to look at or to send with a
 * report, and no search for one that a full or refused folder did not take.
 * A terminal that takes no bytes now is not waited for.
 */
static void wpe_crash_tell(void)
{
 struct pollfd out = { STDERR_FILENO, POLLOUT, 0 };
 const char *what = "xwpe crashed, and its crash file is not finished yet: ";

 if (wpe_crash_filing_alone || poll(&out, 1, 0) != 1 || !(out.revents & POLLOUT))
  return;
 if (wpe_crash_file_is == WPE_CRASH_FILE_WHOLE)
  what = "xwpe crashed.  What is known of it is in ";
 if (wpe_crash_file_is == WPE_CRASH_FILE_NOT_WHOLE)
  what = "xwpe crashed, and its crash file could not be written whole: ";
 if (wpe_crash_say(STDERR_FILENO, what) == 0
     && wpe_crash_say(STDERR_FILENO, wpe_crash_file) == 0)
  (void)wpe_crash_say(STDERR_FILENO, "\n");
}

/** Seconds a terminal gets to take the last of the output at a signal's end. */
#define WPE_LAST_OUTPUT_S 3
/** The terminal of the session, while its last output is waited for. */
static volatile sig_atomic_t wpe_last_output_fd;

/**
 * WpeLastOutputDrop - SIGALRM handler: the terminal did not take the last
 * output in its time.  Without it the wait for the terminal is over.
 */
static void WpeLastOutputDrop(int sig)
{
 (void)sig;
 tcflush(wpe_last_output_fd, TCOFLUSH);
}

/**
 * wpe_last_output_settle - Wait for the terminal to take the last output, a
 * few seconds at most, and drop what it did not take.  Async-signal-safe.
 *
 * What the user gets: a window or a connection whose output is stopped does
 * not keep an editor that has ended.  A kernel with the BSD terminal code, as
 * macOS has, keeps the bytes written to a stopped terminal, and the end of the
 * process that leads the terminal's session (the editor started in place of a
 * shell) waits for them without a limit, where no signal reaches it.  Any
 * other process ends at once, and nothing is done for it.  Every signal but
 * the clock is held from here on: the caller ends the editor next.
 */
static void wpe_last_output_settle(void)
{
 struct sigaction act;
 sigset_t held;
 int fd;

 if (getsid(0) != getpid())
  return;
 fd = open("/dev/tty", O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
 if (fd < 0)
  return;
 wpe_last_output_fd = fd;
 sigfillset(&held);
 sigdelset(&held, SIGALRM);
 memset(&act, 0, sizeof act);
 act.sa_handler = WpeLastOutputDrop;
 sigfillset(&act.sa_mask);
 act.sa_flags = SA_ONSTACK;
 sigaction(SIGALRM, &act, NULL);
 pthread_sigmask(SIG_SETMASK, &held, NULL);
 alarm(WPE_LAST_OUTPUT_S);
 tcdrain(fd);
 alarm(0);
}

/**
 * wpe_end_by_signal - End the editor by @sig, as if it had no handler.  The one
 * way out of a crash and of a SIGTERM or SIGHUP.  Async-signal-safe.
 *
 * What the user gets: the shell or the session manager sees which signal ended
 * the editor, and the end does not wait for a terminal that takes nothing.
 * @sig is let through at the last: the code this one interrupted may hold it.
 */
static void wpe_end_by_signal(int sig)
{
 sigset_t one;

 wpe_last_output_settle();
 signal(sig, SIG_DFL);
 sigemptyset(&one);
 sigaddset(&one, sig);
 pthread_sigmask(SIG_UNBLOCK, &one, NULL);
 raise(sig);
 _exit(EXIT_FAILURE);
}

/* A crash that is being handled: its signal (0 for none), the thread that met
   it, whether the display has been given back, the crash file written and the
   user told. */
static volatile sig_atomic_t wpe_crash_signal;
static volatile sig_atomic_t wpe_crash_released;
static volatile sig_atomic_t wpe_crash_filed;
static volatile sig_atomic_t wpe_crash_told;
static pthread_t wpe_crash_thread;

static void WpeCrashDeadline(int sig);

/**
 * wpe_crash_deadline_arm - Bound what follows, so that a crash never leaves a
 * frozen editor.  The child that writes the crash file keeps the bound it has.
 */
static void wpe_crash_deadline_arm(void)
{
 struct sigaction act;
 sigset_t bell;

 if (wpe_crash_filing_alone)
  return;
 memset(&act, 0, sizeof act);
 act.sa_handler = WpeCrashDeadline;
 sigfillset(&act.sa_mask);
 act.sa_flags = SA_ONSTACK;
 sigaction(SIGALRM, &act, NULL);
 sigemptyset(&bell);
 sigaddset(&bell, SIGALRM);
 pthread_sigmask(SIG_UNBLOCK, &bell, NULL);
 alarm(WPE_CRASH_DEADLINE_S);
}

/**
 * wpe_crash_finish - Give the display back, write the crash file and say where
 * it is, each once, and end.  Where a crash handler goes when it has ended the editor's
 * programs, and when it cannot go on.  The terminal comes first: the file goes
 * to a folder that may not answer.  A terminal that takes no more bytes gets
 * the same bound as the rest, and the file is written after it.
 */
static void wpe_crash_finish(void)
{
 if (!wpe_crash_released)
 {
  wpe_crash_released = 1;
  wpe_crash_deadline_arm();
  (*WpeDisplayReleaseFromHandler)();
 }
 if (!wpe_crash_filed)
 {
  wpe_crash_filed = 1;
  wpe_crash_deadline_arm();
  wpe_crash_file_leave(wpe_crash_signal);
 }
 if (!wpe_crash_told)
 {
  wpe_crash_told = 1;
  wpe_crash_deadline_arm();
  wpe_crash_tell();
 }
 wpe_end_by_signal(wpe_crash_signal);
}

/**
 * WpeCrashDeadline - The crash handler did not finish in its time: a lock the
 * crash left held, or a file or terminal that does not answer.
 */
static void WpeCrashDeadline(int sig)
{
 if (!pthread_equal(pthread_self(), wpe_crash_thread))
 {
  /* Another thread took the alarm: the crashed one goes on, and its calls are
     the ones the crash file names. */
  (void)pthread_kill(wpe_crash_thread, sig);
  return;
 }
 wpe_crash_finish();
}

/**
 * WpeSignalUnknown - The editor crashed: end its programs, give the terminal
 * back, have the crash file written and die by the same signal.  (Without
 * _Fork the editor writes it itself, and ends by SIGALRM when its folder never
 * answers.)
 *
 * What the user gets: a crash never leaves a frozen window or a terminal in
 * raw mode, whatever it damaged.  A crash inside this handler comes back here
 * and goes straight to the end; another thread's waits for the first.
 */
void WpeSignalUnknown(int sig)
{
 if (wpe_crash_signal != 0)
 {
  if (!pthread_equal(pthread_self(), wpe_crash_thread))
   for (;;)
    pause();
  wpe_crash_finish();
 }
 wpe_crash_thread = pthread_self();
 wpe_crash_signal = sig;
 wpe_crash_deadline_arm();
 wpe_end_children_from_handler();
 wpe_run_folder_end_from_handler();    /* quick, and every way on from here ends */
 wpe_crash_finish();
}

/** Room for the handler's own stack: the one that overflowed cannot run it. */
#define WPE_CRASH_STACK_ROOM (64 * 1024)

/**
 * wpe_crash_stack_init - Give the crash signals of the editor's thread a stack
 * of their own, unless something (a sanitizer) already did.
 */
static void wpe_crash_stack_init(void)
{
 static char room[WPE_CRASH_STACK_ROOM];
 stack_t have, ours;

 if (sigaltstack(NULL, &have) != 0 || !(have.ss_flags & SS_DISABLE))
  return;
 memset(&ours, 0, sizeof ours);
 ours.ss_sp = room;
 ours.ss_size = sizeof room;
 sigaltstack(&ours, NULL);
}

/**
 * wpe_crash_signals_take - Hand the signals of a crash to WpeSignalUnknown.
 *
 * None of them is held while the handler runs: a second crash inside it comes
 * back to it, and does not end the editor with the terminal still raw.
 */
static void wpe_crash_signals_take(void)
{
 static const int crashes[] =
 {
  SIGQUIT, SIGILL, SIGABRT, SIGFPE, SIGSEGV,
#ifdef SIGTRAP
  SIGTRAP,
#endif
#ifdef SIGIOT
  SIGIOT,
#endif
#ifdef SIGBUS
  SIGBUS,
#endif
 };
 struct sigaction act;
 size_t i;

 wpe_crash_stack_init();
 memset(&act, 0, sizeof act);
 act.sa_handler = WpeSignalUnknown;
 sigfillset(&act.sa_mask);
 for (i = 0; i < sizeof crashes / sizeof crashes[0]; i++)
  sigdelset(&act.sa_mask, crashes[i]);
 act.sa_flags = SA_NODEFER | SA_ONSTACK;
 for (i = 0; i < sizeof crashes / sizeof crashes[0]; i++)
  sigaction(crashes[i], &act, NULL);
}

/* The children's owner is we_child.c: their slots, the pipe that wakes the
   loop when one ends, and the ring for the unwatched.  The handler below is
   the one place that reaps, and hands each reaped child to it. */

/* The end-request pipe below: no descriptor yet, and what one read takes. */
#define WPE_CHILD_WAKE_NONE (-1)
#define WPE_CHILD_WAKE_DRAIN 64

void WpeSignalChild(int sig)
{
 int saved_errno = errno;

 if (!wpe_signal_on_main_thread())
 {
  /* A library's thread took it: the tables below belong to the editor's
     thread, which may hold SIGCHLD blocked right now to keep a new child
     out of them until it is watched. */
  wpe_signal_forward_to_main(sig);
  errno = saved_errno;
  return;
 }
 /* Use WNOHANG to avoid blocking, and loop to reap all zombies.
    The old wait() call would steal children from pclose/waitpid,
    which made a pclose of a popen'ed command hang.
    errno is kept for the code this signal interrupted.  A watched child
    that ended wakes the loop, which calls its owner back. */
 wpe_child_reap_now();
 errno = saved_errno;
}

static void e_err_save_report_from_handler(void);

/* How long a terminal gets to take what gives it back at an end that was asked. */
#define WPE_END_RELEASE_S 3
/* The end (the signal, or a lost display) whose terminal is being given back
   under that bound; 0 for none. */
static volatile sig_atomic_t wpe_end_releasing;

/**
 * wpe_end_release_bound - The terminal is about to be given back for the end
 * @asked: start the clock on it.  Async-signal-safe.
 *
 * What the user gets: a SIGTERM or SIGHUP ends the editor even when the
 * terminal takes no bytes (Ctrl-S, a stalled connection), and the shell he
 * gets back echoes and reads lines.
 */
static void wpe_end_release_bound(int asked)
{
 sigset_t bell;

 wpe_end_releasing = asked;
 sigemptyset(&bell);
 sigaddset(&bell, SIGALRM);
 pthread_sigmask(SIG_UNBLOCK, &bell, NULL);
 alarm(WPE_END_RELEASE_S);
}

/** wpe_end_release_done - The terminal took it all: the clock stops. */
static void wpe_end_release_done(void)
{
 alarm(0);
 wpe_end_releasing = 0;
}

/**
 * wpe_end_now - In a signal handler: end the editor at once, keeping nothing.
 * @sig: the SIGTERM or SIGHUP that asked for the end.
 *
 * The way out when the editor cannot take its time: the signal came before
 * the editor was set up, in a forked child before it ran its program, or a
 * second time while the first one's save was still running (a save that
 * hangs must never leave the editor impossible to end).  Only
 * async-signal-safe work here (the run's folder is a child's work, a few
 * seconds at most): every child is killed and the display gives the
 * terminal back (the alternate screen, the mouse, the keyboard modes and
 * the line settings), so the shell is usable again, and the signal is
 * raised again with its default action, so the parent sees the usual
 * "killed by SIGTERM".
 */
static void wpe_end_now(int sig)
{
 const int stuck = wpe_end_releasing;   /* the terminal already did not take its release */

 wpe_end_children_from_handler();
 wpe_end_release_bound(sig);           /* the handler may write to a terminal that takes nothing */
 (*WpeDisplayReleaseFromHandler)();
 if (stuck == 0)
  e_err_save_report_from_handler();    /* the copies already written are still named */
 wpe_run_folder_end_cut_short();
 wpe_end_by_signal(sig);
}

/* A SIGTERM or SIGHUP asks the editor to end.  The handler only records
   which signal came and writes one byte to this pipe.  The fd loop watches
   the read end from start-up to exit; the key read of all three displays, a
   dialog, the debugger's answer and a running program or build all wait in
   that loop, so the editor wakes at once there and ends with the emergency
   save.  A debug adapter's answers and its Quit are read on the loop too,
   so the save comes first, and the editor's end then keeps the loop
   running, bounded, until the adapter has ended its program;
   the assistant's synchronous wait asks wpe_end_requested
   on every slice.  The other waits outside the loop are bounded by a
   deadline (language server and build-server replies, web fetches, tool
   commands) or by the user (a program run in the foreground ends the
   editor once it ends).  The pipe never fires otherwise, so it never wakes
   an idle editor. */
#define WPE_END_NONE 0
/* The end request that is no signal: the display went away.  A signal
   number is never negative, so this cannot be taken for one. */
#define WPE_END_DISPLAY_LOST (-1)
static volatile sig_atomic_t wpe_end_signal = WPE_END_NONE;
static int wpe_end_wake_rd = WPE_CHILD_WAKE_NONE;
static int wpe_end_wake_wr = WPE_CHILD_WAKE_NONE;
/* Set once the editor's end has begun (the save runs first).  Read by the
   SIGALRM handler, so it is a signal-safe type. */
static volatile sig_atomic_t e_exit_started = 0;

/* What the lost-display end tells the user: who went away and why.  Copied
   when the end is asked for, because the library's text may not outlive the
   handler that gave it. */
#define E_DISPLAY_LOST_TEXT 160
static char e_display_lost_what[E_DISPLAY_LOST_TEXT];
static char e_display_lost_why[E_DISPLAY_LOST_TEXT];

/**
 * wpe_write_to_from_handler - Write a whole string to @fd, in a signal handler.
 * @text: the string; nothing is written for an empty one.
 */
static void wpe_write_to_from_handler(int fd, const char *text)
{
 size_t left = strlen(text);
 ssize_t put;

 while (left > 0)
 {
  put = write(fd, text, left);
  if (put <= 0)
   return;
  text += put;
  left -= (size_t)put;
 }
}

/** wpe_write_text_from_handler - The same to standard error. */
static void wpe_write_text_from_handler(const char *text)
{
 wpe_write_to_from_handler(STDERR_FILENO, text);
}

/**
 * wpe_tell_display_lost_from_handler - Say which display went away, when the
 * deadline ends the editor.
 *
 * What the user gets: the same line the normal lost-display end prints
 * ("xwpe: connection to the X server lost: reason"), so a window that
 * vanished is explained on the terminal the editor was started from.  The
 * count of unapplied keys is left out: it needs formatting a handler may not
 * do.  Only async-signal-safe calls.
 */
static void wpe_tell_display_lost_from_handler(void)
{
 wpe_write_text_from_handler("xwpe: connection to ");
 wpe_write_text_from_handler(e_display_lost_what);
 wpe_write_text_from_handler(" lost: ");
 wpe_write_text_from_handler(e_display_lost_why);
 wpe_write_text_from_handler("\n");
}

static void wpe_end_on_wake(int fd, void *data);

/* How long the editor may leave an end request unserved.  What the user gets:
   a "kill PID", a closed terminal or a lost display ends the editor, its
   unsaved windows saved, at the loop's next wait, which is a few milliseconds
   away.  If a loop with a bug never gets back to that wait (the editor sits
   deaf to the signal, often at full speed), the editor ends by itself after
   this many seconds instead of outliving its terminal, its display or the
   run that started it for days.  Long enough for any wait that serves the
   loop or asks wpe_end_requested on every slice. */
#define WPE_END_GRACE_S 5

/**
 * wpe_end_deadline_arm - In a handler: start the clock on an end request that
 * was left to the loop.
 *
 * One alarm for the process (the editor uses no other timer of this kind: no
 * library it links calls alarm or setitimer).  A child forked from the editor
 * does not inherit it.  Not armed once the end has begun: its teardown reads
 * and waits must not be interrupted by a late alarm, and the end needs no
 * clock.
 */
static void wpe_end_deadline_arm(void)
{
 if (e_exit_started)
  return;
 alarm(WPE_END_GRACE_S);
}

/**
 * wpe_end_deadline_cancel - The loop took the end request: stop the clock.
 *
 * What the user gets: a save that takes a while is never cut short by the
 * deadline; only a request nobody served is.
 */
static void wpe_end_deadline_cancel(void)
{
 alarm(0);
}

/**
 * WpeEndDeadline - SIGALRM handler: the end request was not served in time, or
 * the terminal did not take what gives it back (wpe_end_release_bound).
 * @sig: SIGALRM, unused.
 *
 * Does nothing when the end has begun and the terminal is not being given
 * back, or when no end was asked for.  Otherwise the editor ends as it does
 * on a second signal (wpe_end_now): children ended, terminal given back, the
 * signal raised with its default action; a lost display's end leaves with
 * status 1 as its normal end does, after telling the user which display went
 * away.  Only async-signal-safe work, as wpe_end_now.
 */
static void WpeEndDeadline(int sig)
{
 const int stuck = wpe_end_releasing;
 int asked = wpe_end_signal;

 (void)sig;
 if (stuck != 0)
  asked = stuck;
 else if (e_exit_started || asked == WPE_END_NONE)
  return;
 if (asked == WPE_END_DISPLAY_LOST)
 {
  if (stuck == 0)
   wpe_tell_display_lost_from_handler();
  wpe_end_children_from_handler();
  (*WpeDisplayReleaseFromHandler)();
  wpe_run_folder_end_cut_short();
  wpe_last_output_settle();
  _exit(1);
 }
 wpe_end_now(asked);
}

/**
 * wpe_end_request_open - Make the pipe a SIGTERM or SIGHUP wakes the editor
 * through, and put it on the fd loop.
 *
 * Called once at start-up, before the handler is installed.  Without a
 * pipe (none could be made, or the loop is full) the handler ends the
 * editor at once as it did before, without the save, so the editor still
 * starts and still ends on the signal.
 */
static void wpe_end_request_open(void)
{
 int fds[2];

 if (wpe_end_wake_rd != WPE_CHILD_WAKE_NONE || pipe(fds) < 0)
  return;
 if (wpe_child_fd_private(fds[0]) < 0 || wpe_child_fd_private(fds[1]) < 0
   || wpe_fd_add(fds[0], POLLIN, wpe_end_on_wake, NULL) < 0)
 {
  close(fds[0]);
  close(fds[1]);
  return;
 }
 wpe_end_wake_rd = fds[0];
 wpe_end_wake_wr = fds[1];
}

/**
 * wpe_end_requested - Has a SIGTERM or SIGHUP asked the editor to end?
 *
 * For a wait outside the fd loop that could otherwise hold the editor (an
 * assistant reply, a debug adapter that never answers): it gives up when
 * this says yes, and the next fd-loop wait saves the user's work and ends.
 * Return: 1 once the end was asked for, else 0.
 */
int wpe_end_requested(void)
{
 return(wpe_end_signal != WPE_END_NONE);
}

/**
 * wpe_end_wake_fd - The descriptor a SIGTERM or SIGHUP makes readable.
 *
 * For a wait outside the fd loop that blocks on a descriptor of its own (the
 * test backend's hold on its fifo): it polls this one too, so the end request
 * wakes it at once instead of after a slice.  The byte is left for the fd
 * loop, which still saves the user's work and ends.
 * Return: the read end of the end-request pipe, or a negative number when
 * the editor has none (the handler then ends the editor by itself).
 */
int wpe_end_wake_fd(void)
{
 return(wpe_end_wake_rd);
}

/**
 * wpe_end_wake - In the handler: wake the editor's loop for the end request.
 *
 * One write() to a non-blocking pipe.  When it fails the pipe is full, so
 * a wake-up is waiting in it already.
 */
static void wpe_end_wake(void)
{
 static const char wake = 1;

 if (write(wpe_end_wake_wr, &wake, 1) < 0)
  return;
}

/**
 * wpe_editor_is_up - Has the editor opened its windows yet?
 *
 * Before that there is nothing to save, and the editor may be waiting
 * outside its loop (the terminal set-up, the Wayland window's first
 * configure), so an end asked for then takes the immediate way out.  Safe
 * in the handler: two plain reads of values the start-up writes once.
 */
static int wpe_editor_is_up(void)
{
 return(WpeEditor != NULL && WpeEditor->mxedt >= 0);
}

/**
 * wpe_end_can_wait - In the handler: may this signal be left to the loop?
 *
 * Not in a child forked from the editor before it runs its program (the
 * pipe is still open there, and the parent must not end for the child's
 * signal), not without a pipe, not before the editor is up, and not when
 * an end was asked for already: the user who sends a second signal later
 * wants the editor gone now, even if the save of the first one hangs
 * (wpe_end_second_is_soon says when it is too soon to mean that).
 * Return: 1 when the loop will end the editor, 0 when the handler must.
 */
static int wpe_end_can_wait(void)
{
 if (wpe_main_pid != 0 && getpid() != wpe_main_pid)
  return(0);
 if (wpe_end_wake_wr == WPE_CHILD_WAKE_NONE)
  return(0);
 if (!wpe_editor_is_up())
  return(0);
 return(wpe_end_signal == WPE_END_NONE);
}

/* How soon after the first end request a second signal is the same request, not the user asking
   again.  systemd sends SIGHUP right after SIGTERM to every login session and terminal scope it
   ends, so a logout is two signals within a few milliseconds. */
#define WPE_END_SECOND_MS 1000L
static volatile long wpe_end_first_ms;   /* when the first end request came, by the monotonic clock */
static volatile long wpe_end_kept_ms;    /* until then the end's copies are being written; 0: they are not */
/* A copy that takes longer than this has stopped, and a second signal ends the editor. */
#define WPE_END_COPY_MS 1000L

/** wpe_end_clock_ms - The monotonic clock in milliseconds; async-signal-safe. */
static long wpe_end_clock_ms(void)
{
 struct timespec ts;

 if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
  return(0);
 return((long)ts.tv_sec * 1000L + (long)(ts.tv_nsec / 1000000L));
}

/**
 * wpe_end_second_is_soon - In the handler: is this signal the same request as the one before it?
 *
 * What the user gets: a logout sends SIGTERM and SIGHUP together, and the editor saves and ends
 * as for one.  A second signal that comes less than a second after the first, when the loop has
 * been left to serve it, changes nothing; the end's deadline bounds the whole.  One that comes
 * later is a user asking again because nothing happened, and ends the editor at once, even in the
 * middle of a save that hangs.  One rule for an end at work: while it says by when its next step
 * is due (wpe_end_keep), a signal is the same request: while it asks the folders, while copy
 * follows copy, and while what comes after the save runs.  Not in a child forked from the editor,
 * which must end by its signal.
 * Return: 1 when the signal is to be ignored.
 */
static int wpe_end_second_is_soon(void)
{
 long now;

 if (wpe_main_pid != 0 && getpid() != wpe_main_pid)
  return(0);
 if (wpe_end_signal == WPE_END_NONE)
  return(0);
 now = wpe_end_clock_ms();
 return(now - wpe_end_first_ms < WPE_END_SECOND_MS || now < wpe_end_kept_ms);
}

/**
 * wpe_end_keep - Say that the end is at work and its next step is due within
 * @ms, or that nothing is to be waited for (0).
 */
static void wpe_end_keep(long ms)
{
 wpe_end_kept_ms = (ms > 0 ? wpe_end_clock_ms() + ms : 0);
}

void WpeSignalTerm(int sig)
{
 int saved_errno = errno;

 if (!wpe_signal_on_main_thread())
 {
  /* A library's thread took it: the editor's own thread ends the editor. */
  wpe_signal_forward_to_main(sig);
  errno = saved_errno;
  return;
 }
 if (wpe_end_second_is_soon())
 {
  errno = saved_errno;
  return;
 }
 if (!wpe_end_can_wait())
 {
  wpe_end_now(sig);
  return;
 }
 wpe_end_first_ms = wpe_end_clock_ms();
 wpe_end_signal = sig;
 wpe_end_wake();
 wpe_end_deadline_arm();            /* a loop that never serves the wake must not hold the editor for ever */
 errno = saved_errno;
}

/* The typed keys the display had delivered and the editor did not apply. */
static int e_display_lost_keys_unapplied = 0;

/**
 * e_display_lost_unapplied - Say how many typed keys were not applied.
 * @keys: the keys received before the display went and left out of the save.
 *
 * What the user gets: the line that says the display is gone ends with the
 * count, so a key typed just before the loss is never lost without a word.
 * Only the Wayland backend can give it: its keys wait in the editor's own
 * queue, where they can be counted.  Xlib's queue cannot be counted safely
 * once the connection is lost, so the X11 line carries no count.  Zero or a
 * negative number adds nothing to the line.
 */
void e_display_lost_unapplied(int keys)
{
 e_display_lost_keys_unapplied = keys > 0 ? keys : 0;
}

/**
 * e_display_lost_line - Print the one line that says the display is gone.
 *
 * It goes to the terminal the editor was started from, the only thing a
 * graphical editor prints there besides the .ESV lines, so the user who
 * comes back to that terminal learns why the window vanished.  When keys
 * were received and not applied, a clause after the reason gives their
 * number.
 */
static void e_display_lost_line(void)
{
 fputs("xwpe: connection to ", stderr);
 wpe_print_shown_units(stderr, e_display_lost_what);
 fputs(" lost: ", stderr);
 wpe_print_shown_units(stderr, e_display_lost_why);
 if (e_display_lost_keys_unapplied > 0)
  fprintf(stderr, "; %d typed keys were not applied",
    e_display_lost_keys_unapplied);
 fputc('\n', stderr);
}

/**
 * e_display_lost - End the editor because its display is gone, keeping the
 * user's work.
 * @what: "the X server" or "the Wayland compositor".
 * @why: the library's reason, in a few words.
 *
 * The compositor crashed, the session ended or a protocol error closed the
 * connection: the window is gone and no key will ever come.  The editor
 * ends as it does on SIGHUP: at its next wait every window with unsaved
 * changes is written to its .ESV file ("xwpe -r" reopens them), the line
 * naming the lost display and the .ESV lines are printed on the terminal
 * the editor was started from, and it exits with code 1, the code Xlib's own
 * handler gave before.  It returns at once, so a display library may call it
 * from inside its error handler; the end itself runs on the editor's own
 * thread.  When the editor is not up yet, or cannot wait, it prints the line
 * and exits at once, as there is nothing to save.  A second call while an
 * end is under way only keeps that end going.
 */
void e_display_lost(const char *what, const char *why)
{
 if (wpe_end_signal != WPE_END_NONE || e_exit_started)
  return;
 snprintf(e_display_lost_what, sizeof e_display_lost_what, "%s", what);
 snprintf(e_display_lost_why, sizeof e_display_lost_why, "%s", why);
 if (!wpe_end_can_wait())
 {
  e_display_lost_line();
  wpe_end_children_from_handler();
  wpe_run_folder_end_cut_short();
  exit(1);
 }
 wpe_end_first_ms = wpe_end_clock_ms();
 wpe_end_signal = WPE_END_DISPLAY_LOST;
 wpe_end_wake();
 wpe_end_deadline_arm();            /* as for a signal: bound the wait for the loop */
}

/* The emergency save writes each window with unsaved changes to its .ESV
   file.  What it did is kept here and told once the terminal is restored,
   where the user can still read it after the editor is gone. */
#define E_ESV_SUFFIX ".ESV"
static struct {
 char name[WPE_PATH_SIZE];   /* the .ESV written, or the window's own name when none could be named */
 char copy[WPE_PATH_SIZE];   /* the file of the copy alone ("" when none was written) */
 int saved;
} e_esv_result[MAXEDT + 1];
static int e_esv_results = 0;
static int e_esv_started = 0;
static int e_esv_reported = 0;      /* the lines naming the copies were printed */
extern int g_bracketed_paste;       /* we_term.c: a terminal paste is streaming, as the decoder sees it */
static int e_end_cut_paste = 0;     /* the end came while a paste was still arriving */
static int e_esv_running = 0;

/**
 * e_emergency_save_running - Is the editor writing its .ESV files?
 *
 * While it is, nobody is there to answer a box: the editor is ending on an
 * error or a signal, and the terminal may be gone.  An error box then
 * neither paints nor waits for a key, so one file that cannot be written
 * does not stop the others from being saved, nor the editor from ending.
 * Return: 1 during the save, else 0.
 */
int e_emergency_save_running(void)
{
 return(e_esv_running);
}

/**
 * e_err_save_remember - Keep in the window which rescue copy the end wrote for it.
 * @f: the window; @o: the outcome of the copy that was written.
 *
 * A Save that is running when the end is asked for finds its copy here: if the
 * Save then ends whole, the copy is taken away again, and if the end cuts the
 * Save, the note for the next start names the copy.
 */
static void e_err_save_remember(FENSTER *f, const WpeWriteOutcome *o)
{
 f->copies.rescue = o->written;
 (void)WPE_FMT_SHOWN(f->copies.rescue_path, "%s", o->path);
}

/**
 * e_esv_replace_oldest - Every name of a window's rescue copy is taken: the
 * oldest of them gives way to the newest text.
 * @f: the window; @shown: receives the file the report names, and says that
 * the oldest copy was replaced; @n: its size.
 * Return: 0 when the copy was written, -1 when no copy of ours could be
 * given up (the names are links, pipes or other users' files).
 *
 * The newest text is never the one dropped.  Only a regular file of this user
 * is replaced.  The calls are the ones the signal handler may make.
 */
static int e_esv_replace_oldest(FENSTER *f, char *shown, size_t n)
{
 WpeWriteOutcome o;
 char *paths[E_COPY_NAMES_MAX];
 int k, count = 0, rc;

 for (k = 1; k <= E_COPY_NAMES_MAX; k++)
 {
  paths[count] = e_copy_path_numbered(f, E_ESV_SUFFIX, k);
  if (paths[count] == NULL)
   break;
  count++;
 }
 rc = wpe_write_copy_give_way(f, paths, count, &o);
 if (rc == 0)
 {
  e_err_save_remember(f, &o);
  (void)wpe_fmt_shown(shown, n, "%s (the oldest copy, replaced: all %d names were taken)", o.path,
                      E_COPY_NAMES_MAX);
 }
 else
  (void)wpe_fmt_shown(shown, n, "%s (every name up to .ESV.%d is taken and no copy was replaced)",
                      f->datnam, E_COPY_NAMES_MAX);
 for (k = 0; k < count; k++)
  FREE(paths[k]);
 return(rc);
}

static int e_recover_original(const char *esv, char *out, size_t n);

/**
 * e_err_save_owns_copy - Is the copy a window was recovered from still a copy of its own name?
 * @f: the window.
 * Return: 1 when NAME.ESV (or NAME.ESV.N) it owns is a copy of the file the window has now, 0 after a
 * Save As gave it another name.
 */
static int e_err_save_owns_copy(FENSTER *f)
{
 char *present = e_copy_path_numbered(f, E_ESV_SUFFIX, 1);
 char original[WPE_PATH_SIZE];
 size_t len;
 int same = 0;

 if (present == NULL)
  return(0);
 len = strlen(present);
 if (len > strlen(E_ESV_SUFFIX) && e_recover_original(f->copies.esv_path, original, sizeof original) > 0)
  same = (strlen(original) == len - strlen(E_ESV_SUFFIX) && strncmp(original, present, strlen(original)) == 0);
 FREE(present);
 return(same);
}

/**
 * e_err_save_window - Write one window with unsaved changes to its .ESV
 * file, beside its own file.
 * @f: a text window with unsaved changes; @shown: receives the file the
 * report names (the .ESV, or the window's own name when no .ESV name fits);
 * @n: its size.
 *
 * The user's work survives the end of the editor, and "wpe -r" brings it
 * back.  No backup is made: the .ESV is not the user's file, and the
 * backup of an .ESV would be named like the backup of the file itself.
 *
 * The window is not renamed: the copy is made under its own name by the write
 * owner, which never writes through a link or into a file that is not an old
 * copy of ours.  A name that is taken by such a file is refused and the
 * report says the .ESV could not be saved.
 * Return: 0 when it was written, -1 when it could not be.
 */
static int e_err_save_window(FENSTER *f, char *shown, size_t n)
{
 WpeWriteOutcome o;
 char *esv;
 int rc = -1, k;

 /* A window brought back by wpe -r owns the copy it came from: its next copy
    goes over that one (whole first, then one rename), so ends in a row do not
    pile up copies.  A copy someone changed since is left alone and the text
    takes a name of its own below. */
 if (f->copies.esv.known && f->copies.esv_path[0] != '\0' && !e_err_save_owns_copy(f))
 {
  /* A Save As gave the window another name: the copy it was recovered from belongs to the old
     name, so the text never goes under it. */
  memset(&f->copies.esv, 0, sizeof f->copies.esv);
  f->copies.esv_path[0] = '\0';
 }
 if (f->copies.esv.known && f->copies.esv_path[0] != '\0')
 {
  rc = wpe_write_copy_over(f, f->copies.esv_path, &f->copies.esv, &o);
  if (rc == 0)
  {
   e_err_save_remember(f, &o);
   (void)wpe_fmt_shown(shown, n, "%s", o.path);
   return(0);
  }
 }
 /* The copy is made with O_EXCL under NAME.ESV, then NAME.ESV.2 and so on:
    a name that stands, from this run or from an earlier session, is never
    replaced, and no look at names is needed.  The count is bounded. */
 for (k = 1; k <= E_COPY_NAMES_MAX; k++)
 {
  esv = e_copy_path_numbered(f, E_ESV_SUFFIX, k);
  if (esv == NULL)
  {
   (void)wpe_fmt_shown(shown, n, "%s", f->datnam);
   return(-1);
  }
  rc = wpe_write_copy_new(f, esv, &o);
  (void)wpe_fmt_shown(shown, n, "%s", o.path);
  if (rc == 0)
   e_err_save_remember(f, &o);
  FREE(esv);
  if (rc == 0 || !o.planted)
   return(rc);
 }
 return(e_esv_replace_oldest(f, shown, n));
}

/**
 * e_err_save_wanted - Does this window hold work the emergency save keeps?
 * @f: a window of the editor.
 * Return: 1 for a text window with unsaved changes and some text, else 0.
 */
static int e_err_save_wanted(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 if (!DTMD_ISTEXT(f->dtmd) || !f->save)
  return(0);
 if (!wpe_write_window_is_a_file(f))
  return(0);                    /* no file behind it: nothing to keep beside one */
 return(b->mxlines > 1 || wpe_row_len(b, 0) > 0);
}

/**
 * e_err_save_note - Keep what the save did with one window for the report.
 * @shown: the file the save named (the .ESV it wrote, or tried to);
 * @saved: whether it was written; @copy: the file of the copy alone.
 */
static void e_err_save_note(const char *shown, int saved, const char *copy)
{
 if (e_esv_results > MAXEDT)
  return;
 (void)WPE_FMT_SHOWN(e_esv_result[e_esv_results].name, "%s", shown);
 (void)WPE_FMT_SHOWN(e_esv_result[e_esv_results].copy, "%s", copy);
 e_esv_result[e_esv_results].saved = saved;
 e_esv_results++;
}

/* The longest list of where the copies came from, and the longest stem a copy in
   the state folder keeps of its file's name: NAME.ESV.NN still fits a name. */
#define E_ESV_LIST_MAX 8192
#define E_ESV_STEM_MAX (WPE_PLATFORM_NAME_MAX - 8)

/* How far the end has got with a window: nothing to keep, waiting for its
   folder, waiting for the state folder, or done. */
enum { E_ESV_NONE, E_ESV_PENDING, E_ESV_NEEDS_STATE, E_ESV_DONE };

/* A folder heard this much later than the state folder is slow: its window's
   copy goes to the state folder. */
#define E_ESV_LATE_MS 250L

/* The folders the end asks about, and where it keeps the copies that cannot
   stand beside their files. */
static struct {
 const char *folder[MAXEDT + 2];   /* each folder once: the windows', then the state folder */
 char answered[MAXEDT + 2];
 int folders;
 char state[WPE_PATH_SIZE];
 int state_at;               /* its place in folder, -1 when it has none */
 int state_answers;          /* the state folder was asked, and answered */
 long heard_at;              /* with the state folder heard, when the end began to wait for the others; else 0 */
 long asked_until;           /* when the wait for the folders is over, 0 once it is */
 char window[MAXEDT + 1];    /* E_ESV_..., each window */
 char shown[MAXEDT + 1][WPE_PATH_SIZE];   /* the file the report names for it */
 WpeOwnDir dir;              /* the folder for those copies ("" until one is needed) */
 int used;                   /* a copy was written there */
 char list[E_ESV_LIST_MAX];  /* one line a copy there: its name and its file's folder */
 size_t listed;
} e_esv_far;

/** e_err_save_folder_nr - The place of @folder among those to ask, added when it is new. */
static int e_err_save_folder_nr(const char *folder)
{
 int i;

 for (i = 0; i < e_esv_far.folders; i++)
  if (strcmp(e_esv_far.folder[i], folder) == 0)
   return(i);
 e_esv_far.folder[e_esv_far.folders] = folder;
 return(e_esv_far.folders++);
}

/** e_err_save_list - Add the copy @copy of a file of @folder to the list. */
static void e_err_save_list(const char *copy, const char *folder)
{
 size_t left = sizeof e_esv_far.list - e_esv_far.listed;

 if (wpe_fmt_whole(e_esv_far.list + e_esv_far.listed, left, "%s: from %s\n", copy, folder) != WPE_FMT_OK)
 {
  e_esv_far.list[e_esv_far.listed] = '\0';
  return;
 }
 e_esv_far.listed += strlen(e_esv_far.list + e_esv_far.listed);
}

/** e_err_save_stem - How many bytes of @name a copy in the state folder keeps, cut between characters. */
static int e_err_save_stem(const char *name)
{
 size_t n = strlen(name);

 if (n <= E_ESV_STEM_MAX)
  return((int)n);
 return(e_utf8_cluster_floor((const unsigned char *)name, (int)n, E_ESV_STEM_MAX));
}

/**
 * e_err_save_new_in_state - Write a window's text to a new copy in this
 * editor's folder below the state folder, and add it to the list.
 * @f: the window; @o: receives the outcome, its path the copy's.
 * Return: 0 when written, -1 when not.
 */
static int e_err_save_new_in_state(FENSTER *f, WpeWriteOutcome *o)
{
 char name[WPE_NAME_SIZE], path[WPE_PATH_SIZE];
 int fit, k;

 if (e_esv_far.dir.path[0] == '\0' && wpe_write_rescue_dir(&e_esv_far.dir) != 0)
  return(-1);
 for (k = 1; k <= E_COPY_NAMES_MAX; k++)
 {
  int stem = e_err_save_stem(f->datnam);

  fit = (k == 1 ? WPE_FMT_WHOLE(name, "%.*s%s", stem, f->datnam, E_ESV_SUFFIX)
                : WPE_FMT_WHOLE(name, "%.*s%s.%d", stem, f->datnam, E_ESV_SUFFIX, k));
  if (fit != WPE_FMT_OK || wpe_path_join(path, sizeof path, e_esv_far.dir.path, name) != 0)
   return(-1);
  if (wpe_write_copy_new(f, path, o) == 0)
  {
   wpe_write_rescue_private(o->path);
   e_err_save_list(name, f->dirct);
   e_esv_far.used = 1;
   return(0);
  }
  if (!o->planted)
   return(-1);
 }
 return(-1);
}

/**
 * e_err_save_over_ahead - Write a window's text over the copy made of it
 * before its Save went to a slow folder.
 * @f: the window; @o: receives the outcome.
 * Return: 0 when written, -1 when it has no such copy or it could not be.
 *
 * What the user gets: one copy of the window's text, under one name.
 */
static int e_err_save_over_ahead(FENSTER *f, WpeWriteOutcome *o)
{
 const char *name = strrchr(f->copies.ahead_path, '/');

 if (name == NULL || wpe_write_copy_over(f, f->copies.ahead_path, &f->copies.ahead, o) != 0)
  return(-1);
 f->copies.ahead_path[0] = '\0';    /* it is the rescue copy now */
 e_err_save_list(name + 1, f->dirct);
 e_esv_far.used = 1;
 return(0);
}

/**
 * e_err_save_in_state - Write a window's rescue copy in this editor's folder
 * below the state folder, because its own folder is silent, slow or refused it.
 * @f: the window; @shown: receives the copy's name when it was written; @n: its
 * size.
 * Return: 0 when written, -1 when not.
 */
static int e_err_save_in_state(FENSTER *f, char *shown, size_t n)
{
 WpeWriteOutcome o;

 if (!e_esv_far.state_answers)
 {
  if (f->copies.ahead_path[0] == '\0')
   return(-1);
  (void)wpe_fmt_shown(shown, n, "%s", f->copies.ahead_path);   /* it stands there since before the Save */
  return(0);
 }
 if (e_err_save_over_ahead(f, &o) != 0 && e_err_save_new_in_state(f, &o) != 0)
  return(-1);
 e_err_save_remember(f, &o);
 (void)wpe_fmt_shown(shown, n, "%s", o.path);
 return(0);
}

/** e_err_save_keep - A second signal waits: for what is left of the question, and for the next copy. */
static void e_err_save_keep(void)
{
 long left = e_esv_far.asked_until - wpe_end_clock_ms();

 wpe_end_keep((left > 0 ? left : 0) + WPE_END_COPY_MS);
}

/** e_err_save_finished - Note for the report what became of window @i. */
static void e_err_save_finished(const FENSTER *f, int i, int saved)
{
 e_err_save_note(e_esv_far.shown[i], saved, f->copies.rescue_path);
 e_esv_far.window[i] = E_ESV_DONE;
 wpe_end_keep(WPE_END_COPY_MS);     /* copies go on being written */
}

/** e_err_save_beside - Window @i's copy beside its file, its folder having answered. */
static void e_err_save_beside(FENSTER *f, int i)
{
 if (e_err_save_window(f, e_esv_far.shown[i], sizeof e_esv_far.shown[i]) == 0)
  e_err_save_finished(f, i, 1);
 else
  e_esv_far.window[i] = E_ESV_NEEDS_STATE;
}

/**
 * e_err_save_to_state - Window @i's copy in the state folder, for a folder that
 * is silent or refused it.  One that goes nowhere is reported with the reason
 * its own folder gave.
 */
static void e_err_save_to_state(FENSTER *f, int i)
{
 int rc = e_err_save_in_state(f, e_esv_far.shown[i], sizeof e_esv_far.shown[i]);

 e_err_save_finished(f, i, rc == 0);
}

/** e_err_save_copy_unheard - Does the window's copy go over one in a state folder not heard from? */
static int e_err_save_copy_unheard(const FENSTER *f)
{
 size_t n = strlen(e_esv_far.state);

 return(!e_esv_far.state_answers && n > 0 && f->copies.esv.known &&
        strncmp(f->copies.esv_path, e_esv_far.state, n) == 0);
}

/** e_err_save_answered - Has the folder of window @f said it is there? */
static int e_err_save_answered(const FENSTER *f)
{
 return(e_esv_far.answered[e_err_save_folder_nr(f->dirct)]);
}

/**
 * e_err_save_heard_late - Are the folders that answer now slow ones?
 *
 * What the user gets: a copy is some twenty calls, so beside a file on a slow
 * network it takes longer than the end may have; the state folder takes it at
 * once.  Measured against the state folder, so on a machine that is slow as a
 * whole the copies stay beside their files.
 */
static int e_err_save_heard_late(void)
{
 return(e_esv_far.heard_at != 0 && wpe_end_clock_ms() - e_esv_far.heard_at >= E_ESV_LATE_MS);
}

/**
 * e_err_save_heard - Write every copy that waits for nothing more, as the
 * folders answer: a window of a folder that lives is kept at once, whatever
 * stands before it, and the state folder is waited for only when a copy goes
 * there.  Return: 1 while a window still waits.
 */
static int e_err_save_heard(void *data)
{
 ECNT *cn = data;
 int i, waiting = 0, late = e_err_save_heard_late();

 e_esv_far.state_answers = (e_esv_far.state_at >= 0 && e_esv_far.answered[e_esv_far.state_at]);
 wpe_end_keep(WPE_END_COPY_MS);     /* a copy that hangs is not the question */
 for (i = 0; i <= cn->mxedt; i++)
 {
  if (e_esv_far.window[i] != E_ESV_PENDING || !e_err_save_answered(cn->f[i]) ||
      e_err_save_copy_unheard(cn->f[i]))
   continue;
  if (late)
   e_esv_far.window[i] = E_ESV_NEEDS_STATE;
  else
   e_err_save_beside(cn->f[i], i);
 }
 for (i = 0; i <= cn->mxedt; i++)
 {
  if (e_esv_far.window[i] == E_ESV_NEEDS_STATE && e_esv_far.state_answers)
   e_err_save_to_state(cn->f[i], i);
  waiting |= (e_esv_far.window[i] == E_ESV_PENDING || e_esv_far.window[i] == E_ESV_NEEDS_STATE);
 }
 e_err_save_keep();                 /* back to waiting for the folders */
 if (e_esv_far.state_answers)
  e_esv_far.heard_at = wpe_end_clock_ms();
 return(waiting);
}

/**
 * e_err_save_the_rest - The waiting is over: what has no copy yet gets one in
 * the state folder, or is reported as not saved.
 */
static void e_err_save_the_rest(ECNT *cn)
{
 int i;

 for (i = 0; i <= cn->mxedt; i++)
  if (e_esv_far.window[i] == E_ESV_PENDING && e_err_save_answered(cn->f[i]))
  {
   cn->f[i]->copies.esv.known = 0;       /* the copy it came from cannot be reached */
   e_err_save_beside(cn->f[i], i);
  }
 for (i = 0; i <= cn->mxedt; i++)
  if (e_esv_far.window[i] == E_ESV_PENDING || e_esv_far.window[i] == E_ESV_NEEDS_STATE)
   e_err_save_to_state(cn->f[i], i);
}

/** e_err_save_say_where - Leave the list of the copies in the state folder and the note for the next start. */
static void e_err_save_say_where(void)
{
 if (!e_esv_far.used)
  return;
 wpe_write_rescue_list(e_esv_far.list, e_esv_far.listed);
 wpe_write_rescue_note(e_esv_far.dir.path);
}

/* --- the copies ahead of a Save to a slow folder --- */

static char e_esv_slow_folder[WPE_PATH_SIZE];  /* the folder that was slow, while copies ahead of it stand; else "" */

/** e_err_save_was_slow - Is @f a window of the slow folder the copies were made for? */
static int e_err_save_was_slow(const FENSTER *f)
{
 return(e_esv_slow_folder[0] != '\0' && f->copies.ahead_path[0] != '\0' &&
        strcmp(f->dirct, e_esv_slow_folder) == 0);
}

/** e_err_save_one_ahead - Copy window @i to the state folder.  The end's report can name it from here on. */
static void e_err_save_one_ahead(FENSTER *f, int i)
{
 WpeWriteOutcome o;

 if (e_err_save_new_in_state(f, &o) != 0)
  return;
 f->copies.ahead = o.written;
 if (WPE_FMT_WHOLE(f->copies.ahead_path, "%s", o.path) != WPE_FMT_OK)
  f->copies.ahead_path[0] = '\0';
 (void)WPE_FMT_SHOWN(e_esv_far.shown[i], "%s", o.path);
}

/* The copies, their list and their notes are some three hundred calls on the state folder: with
   one that takes longer than this for a call they would take longer than many a Save. */
#define E_ESV_HOME_CALL_MS 5

/* No further copy is begun when those before it have taken this long. */
#define E_ESV_AHEAD_MS 1000L

/* A network folder is copied ahead of although it answered at once: the state folder's answer has
   this long then, at the least. */
#define E_ESV_HOME_ANSWER_LEAST_MS 50

/** e_err_save_home_is_quick - Does the state folder answer in half of @ms, and take no time for a call? */
static int e_err_save_home_is_quick(long ms)
{
 int wait = (ms / 2 > E_ESV_HOME_ANSWER_LEAST_MS ? (int)(ms / 2) : E_ESV_HOME_ANSWER_LEAST_MS);

 return(wpe_write_state_path(e_esv_far.state, sizeof e_esv_far.state) == 0 &&
        wpe_far_answers(e_esv_far.state, wait) &&
        wpe_far_is_quick(e_esv_far.state, E_ESV_HOME_CALL_MS));
}

/** e_err_save_all_ahead - Copy @saving first, its file is about to be cut, and then the others while there is time. */
static void e_err_save_all_ahead(ECNT *cn, const FENSTER *saving)
{
 long begun = wpe_end_clock_ms();
 int i, saved = e_window_slot(cn, saving);

 if (saved > 0)
  e_err_save_one_ahead(cn->f[saved], saved);
 for (i = 0; i <= cn->mxedt && wpe_end_clock_ms() - begun < E_ESV_AHEAD_MS; i++)
  if (i != saved && e_err_save_wanted(cn->f[i]))
   e_err_save_one_ahead(cn->f[i], i);
}

/**
 * e_err_save_ahead - Before a write goes to a folder that was slow, or one that is
 * not of this machine: copy the text of every window with unsaved changes, and of
 * @saving, to the state folder.
 * @saving: the window that is written; @ms: how long its folder took to answer.
 *
 * What the user gets: every text is on his own disk before the editor goes into
 * a folder it may not come back from in time.  The list and the note for the
 * next start are there too, so nothing is left for the end to do.  With a home
 * folder that is slow itself no copy is made, and the copies never keep a Save
 * waiting for much longer than a second.
 */
void e_err_save_ahead(const FENSTER *saving, long ms)
{
 ECNT *cn = WpeEditor;

 if (cn == NULL || e_esv_started || e_esv_running || e_esv_slow_folder[0] != '\0')
  return;
 e_esv_running = 1;                 /* no box, and an end asked for now waits this moment */
 if (e_err_save_home_is_quick(ms) &&
     wpe_path_copy(e_esv_slow_folder, sizeof e_esv_slow_folder, saving->dirct) == 0)
 {
  e_err_save_all_ahead(cn, saving);
  e_err_save_say_where();
 }
 e_esv_running = 0;
}

/** e_err_save_list_again - The list of the copies in the state folder starts anew. */
static void e_err_save_list_again(void)
{
 e_esv_far.used = 0;
 e_esv_far.listed = 0;
 e_esv_far.list[0] = '\0';
}

/** e_err_save_ahead_remove - The copy made ahead of window @f goes. */
static void e_err_save_ahead_remove(FENSTER *f)
{
 if (f->copies.ahead_path[0] == '\0')
  return;
 wpe_write_copy_remove(f->copies.ahead_path, &f->copies.ahead);
 f->copies.ahead_path[0] = '\0';
}

/** e_err_save_folder_undo - No copy stands in the state folder any more: this editor's folder there goes. */
static void e_err_save_folder_undo(void)
{
 e_err_save_list_again();
 wpe_write_rescue_undo();
 e_esv_far.dir.path[0] = '\0';
}

/**
 * e_err_save_ahead_drop - The slow write is over and the user goes on: the
 * copies made ahead of it go.
 *
 * What the user gets: no copy of a text he still has in front of him is offered
 * at a later start.
 */
static void e_err_save_ahead_drop(void)
{
 int i;

 if (e_esv_slow_folder[0] == '\0' || e_esv_started)
  return;
 e_esv_slow_folder[0] = '\0';
 for (i = 0; i <= WpeEditor->mxedt; i++)
  e_err_save_ahead_remove(WpeEditor->f[i]);
 e_err_save_folder_undo();
}

/**
 * e_err_save_ahead_settle - The end has written its copies: one made ahead stays
 * only where it is the window's copy.
 * @cn: the desktop.
 *
 * What the user gets: each text once, beside its file when its folder is quick.
 * Nothing is touched in a state folder that has gone silent since.
 */
static void e_err_save_ahead_settle(ECNT *cn)
{
 int i;

 if (e_esv_slow_folder[0] == '\0' || (e_esv_far.state_at >= 0 && !e_esv_far.state_answers))
  return;
 e_esv_slow_folder[0] = '\0';
 for (i = 0; i <= cn->mxedt; i++)
  e_err_save_ahead_remove(cn->f[i]);
 if (!e_esv_far.used)
  e_err_save_folder_undo();
}

/**
 * e_err_save_ahead_report_from_handler - Name the copies made ahead, when the
 * editor is ended inside the slow write.  Only async-signal-safe calls.
 */
static void e_err_save_ahead_report_from_handler(void)
{
 int i;

 if (e_esv_slow_folder[0] == '\0' || e_esv_started)
  return;
 for (i = 0; i <= WpeEditor->mxedt; i++)
  if (WpeEditor->f[i]->copies.ahead_path[0] != '\0')
  {
   wpe_write_to_from_handler(STDOUT_FILENO, "File ");
   wpe_write_to_from_handler(STDOUT_FILENO, e_esv_far.shown[i]);
   wpe_write_to_from_handler(STDOUT_FILENO, " saved!\n");
  }
}

/**
 * e_err_save_ask - Ask every folder the copies could go to, all at once: the
 * windows' and the state folder.  One wait, however many of them are dead, and
 * each copy is written as soon as the folders it needs have answered.
 * @cn: the desktop.
 */
static void e_err_save_ask(ECNT *cn)
{
 int i, wanted = 0;

 e_esv_far.state_at = -1;
 for (i = 0; i <= cn->mxedt; i++)
  if (e_esv_far.window[i] == E_ESV_PENDING)
  {
   wanted = 1;
   cn->f[i]->copies.rescue_path[0] = '\0';
   (void)WPE_FMT_SHOWN(e_esv_far.shown[i], "%s", cn->f[i]->datnam);
   if (e_err_save_was_slow(cn->f[i]))
    e_esv_far.window[i] = E_ESV_NEEDS_STATE;       /* its folder was slow a moment ago: not asked again */
   else
    (void)e_err_save_folder_nr(cn->f[i]->dirct);
  }
 if (!wanted)
  return;
 if (wpe_write_state_path(e_esv_far.state, sizeof e_esv_far.state) == 0)
  e_esv_far.state_at = e_err_save_folder_nr(e_esv_far.state);
 else
  e_esv_far.state[0] = '\0';
 e_esv_far.asked_until = wpe_end_clock_ms() + WPE_FAR_ANSWER_MS;
 e_err_save_keep();                 /* a second signal waits for the question */
 wpe_far_answers_as_heard(e_esv_far.folder, e_esv_far.folders, WPE_FAR_ANSWER_MS,
                          e_esv_far.answered, e_err_save_heard, cn);
 e_esv_far.asked_until = 0;
 e_err_save_keep();                 /* and then for copies that go on being written */
}

void e_err_save()
{
 ECNT *cn = WpeEditor;
 int i;

 /* Once per run: the error exit and a signal can both reach it. */
 if (e_esv_started || !cn)
  return;
 e_esv_started = 1;
 e_esv_running = 1;
 e_err_save_list_again();           /* the copies made ahead are listed again when they stay */
 for (i = 0; i <= cn->mxedt; i++)
  e_esv_far.window[i] = (e_err_save_wanted(cn->f[i]) ? E_ESV_PENDING : E_ESV_NONE);
 e_err_save_ask(cn);
 e_err_save_the_rest(cn);
 e_err_save_ahead_settle(cn);
 e_err_save_say_where();
 wpe_end_keep(0);
 e_esv_running = 0;
}

/**
 * e_err_save_report - Tell the user which .ESV files were written.
 *
 * Printed after the terminal is restored, so it stays on the screen the
 * user returns to; a file that could not be saved is named too.
 */
static void e_err_save_report(void)
{
 int i;

 if (e_end_cut_paste)
  printf("A paste was still arriving: its rest was not kept.\n");
 for (i = 0; i < e_esv_results; i++)
 {
  /* The name of a copy a Save took away again (it ended whole after the end was asked for) is
     not told: the file holds the text. */
  if (e_esv_result[i].saved && e_esv_result[i].copy[0] != '\0' && access(e_esv_result[i].copy, F_OK) != 0)
   continue;
  fputs("File ", stdout);
  wpe_print_shown_units(stdout, e_esv_result[i].name);
  if (e_esv_result[i].saved)
   fputs(" saved!\n", stdout);
  else
   fputs(" could not be saved!\n", stdout);
 }
 e_esv_reported = 1;
}

/**
 * e_err_save_report_from_handler - The same lines when a second signal ends the
 * editor after copies were written, unless they were printed already.  Only
 * async-signal-safe calls; the names were made safe to show when noted.
 */
static void e_err_save_report_from_handler(void)
{
 int i;

 if (e_esv_reported || (wpe_main_pid != 0 && getpid() != wpe_main_pid))
  return;
 e_err_save_ahead_report_from_handler();
 for (i = 0; i < e_esv_results; i++)
 {
  wpe_write_to_from_handler(STDOUT_FILENO, "File ");      /* where the usual end names them */
  wpe_write_to_from_handler(STDOUT_FILENO, e_esv_result[i].name);
  wpe_write_to_from_handler(STDOUT_FILENO, e_esv_result[i].saved ? " saved!\n" : " could not be saved!\n");
 }
}

#ifdef DEBUGGER
/* The longest the editor's end waits for the children it is ending.  An
   adapter's way out is the longest (no answer to `disconnect`, the grace,
   SIGKILL and its kill grace); a language server's, the build server's and
   a setup command's are the owner's ladder alone, shorter, and all of them
   run at once. */
#define E_EXIT_CHILDREN_MAX_MS E_DAP_CLOSE_MAX_MS

/**
 * e_exit_children_gone - Have the children the editor's end is ending gone?
 *
 * Every debug adapter Quit ended, and every child whose end the owner's
 * ladder still runs (a language server, the build server, a setup command).
 * Return: 1 once none is left.
 */
static int e_exit_children_gone(void)
{
 extern int e_d_dap_all_closed(void);
#ifdef WPE_AI

 /* the sessions of the assistant's commands, ended just before the wait */
 if (!wpe_contain_sessions_gone())
  return(0);
#endif
 return(e_d_dap_all_closed() && wpe_child_ending() == 0);
}
#endif

/**
 * e_exit_display_end - Close the display.  At an end that was asked the
 * terminal gets a bounded time: nobody may be there to let its output go on.
 */
static void e_exit_display_end(void)
{
 if (wpe_end_signal != WPE_END_NONE)
  wpe_end_release_bound(wpe_end_signal);
 (*WpeDisplayEnd)();
}

/**
 * e_exit_teardown - Stop what the editor started and give the terminal back.
 *
 * The debugger, the language server and a running build are ended, so none
 * of them outlives the editor, and the display is closed.  Giving the
 * terminal back is the display's own business (WpeDisplayEnd): the editor
 * writes nothing to a terminal after that, and a graphical display never
 * wrote to the terminal it was started from.
 */
static void e_exit_teardown(void)
{
 /* What an assistant command left running in the background is asked to end
    first, so it goes during the bounded wait below (a build without the
    debugger has no wait: it is killed at once, further down). */
 wpe_child_rest_end_all(SIGTERM);
#ifdef DEBUGGER
 extern void e_lsp_ui_shutdown(void);
 extern void e_d_dap_end_at_exit(void);
 extern void e_d_end_at_exit(void);

 /* A debug adapter is told to end its program, a line debugger to quit
    (so it ends its program itself), and the language server (Metals etc.)
    to shut down and then ended, so its JVM does not linger after xwpe
    quits; the work was saved before this.  All of them then get one bounded
    time to go, on the loop: one that ignores what it was told is killed
    after the grace of the editor's children's owner, well within it. */
 e_d_dap_end_at_exit();
 e_d_end_at_exit();
 e_lsp_ui_shutdown();
#ifdef WPE_AI_AGENT_HOST
 {
  extern void wpe_ai_host_shutdown(void);

  /* A hosted engine at rest reads the end of its input and writes down its conversation meanwhile. */
  wpe_ai_host_shutdown();
 }
#endif
#ifdef WPE_AI
 {
  /* A command of the assistant that is still running: its whole session
     is ended now, and the wait below includes it. */
  wpe_contain_end_sessions();
 }
#endif
 if (!e_exit_children_gone())
  wpe_fd_end_wait(e_exit_children_gone, E_EXIT_CHILDREN_MAX_MS);
#endif
#ifdef PROG
 /* A build in its own process group would outlive the editor. */
 e_build_end_at_exit();
#endif
 /* Whatever is left (a child that did not go in time, one nothing above
    knows how to ask) is killed with its group, without a wait.  A group
    that emptied meanwhile is looked at first, so its number, which may
    name another group by now, is never signalled. */
 wpe_child_rest_kill_commands();
 wpe_child_end_from_handler();
#ifdef WPE_AI
 {
  /* A command of the assistant that was still running: the look at what it
     left in git's own places runs before the editor is gone.  A signal's end
     leaves by raising the signal, so no exit handler would do it.  (Without
     a debugger build there was no wait above: the sessions are ended here.) */
  wpe_contain_end_sessions();
  wpe_contain_finish_runs();
  wpe_contain_rooms_drop_all();      /* every start is over: the private copies go before the run's folder does */
  wpe_ai_checkpoint_end();           /* the checkpoint's copies go with a review that was answered */
 }
#endif
 e_exit_display_end();
}

static void e_notices_print_kept(void);

/* How long the end that follows the save takes at most: the bounded time its children get to go,
   then the removal of the run's folder.  A signal that asks again meanwhile is the same request;
   after it, one ends an end that hangs at once. */
#define E_EXIT_END_KEPT_MS 8000L

/**
 * e_exit_session - The one way the editor ends.
 * @keep_work: write the windows with unsaved changes to .ESV files first.
 *
 * The save comes before anything that can take time (the language server
 * gets seconds to stop) or fail (a display that is gone), so the user's
 * work is on disk even if the end is cut short.
 */
static void e_exit_session(int keep_work)
{
 e_exit_started = 1;
 e_work_close_all();          /* a long work is over: the files below are written first */
 wpe_end_deadline_cancel();  /* the end has begun: no alarm may cut into its waits */
 if (keep_work)
  e_err_save();
 else
  e_err_save_ahead_drop();   /* Quit saved a window of a slow folder last: no key came after it */
 wpe_end_keep(E_EXIT_END_KEPT_MS);  /* asked again from here on, the end is left to finish */
#ifdef WPE_AI
 (void)wpe_conv_flush_pending();   /* a save that found the record held: one last try, with no wait */
#endif
 e_exit_teardown();
 e_notices_print_kept();  /* after the display's end, where the user can read them */
 wpe_end_release_done();
 wpe_run_folder_end();    /* last: the teardown above still writes below it */
}

/* Why the editor ended on a serious error: the first one told, which is the
   cause, and the second that ended it while the first still asked, for the
   lines after "Error-Exit!".  Nobody has read them: the first box was still
   up.  More than two are not kept: the first two say what began it. */
#define E_EXIT_REASON_MAX   256
#define E_EXIT_REASONS      2
static char e_exit_reason[E_EXIT_REASONS][E_EXIT_REASON_MAX];
static int  e_exit_reasons = 0;

/**
 * e_print_shown - Write a text that is not ours to a terminal, unit by unit.
 * @out: the stream; @text: what it says.
 *
 * An error's text can come from a language server, a build server or a file's
 * name, and a control byte in it would act on the user's terminal (rename its
 * window, recolour it).  Each unit goes through the shared rule, so the
 * terminal gets the same safe text the box shows.
 */
static void e_print_shown(FILE *out, const char *text)
{
 wpe_print_shown_units(out, text);
 fputc('\n', out);
}

/**
 * e_exit_reason_set - Keep the words of a serious error that ends the editor.
 * @text: what went wrong.
 *
 * Printed after the terminal is restored, beside the .ESV files that were
 * written, the first one first, so the cause is said and a second serious
 * error told while the first one asks is not lost.
 */
void e_exit_reason_set(const char *text)
{
 if (text == NULL || e_exit_reasons >= E_EXIT_REASONS)
  return;
 WPE_FMT_SHOWN(e_exit_reason[e_exit_reasons], "%s", text);
 e_exit_reasons++;
}

/**
 * e_exit_reason_print - Say why the editor ended, on the terminal it gave back.
 */
static void e_exit_reason_print(void)
{
 int i;

 for (i = 0; i < e_exit_reasons; i++)
  e_print_shown(stdout, e_exit_reason[i]);
}

/**
 * e_notices_print_kept - Print the notices nobody has seen, as the editor ends.
 *
 * What a background task reported and the key loop's turn never showed (the
 * editor ended first, by a signal or a lost display) is on the terminal the
 * user returns to, as the .ESV lines are, with no control byte of its own.
 */
static void e_notices_print_kept(void)
{
 char text[WPE_PAINT_NOTICE_TEXT];

 while (wpe_paint_notice_take(text, sizeof text, NULL))
  e_print_shown(stderr, text);
}

static int e_exit_forced = 0;

/**
 * e_exit_status_force - After a serious error the editor leaves with its status.
 * @n: the status the error asked for.
 *
 * The save question the error offers may end the editor by itself with 0
 * (Yes or No); what the user answered is still done, but a script that ran the
 * editor learns that an error ended it.
 */
void e_exit_status_force(int n)
{
 e_exit_forced = n;
}

void e_exit(int n)
{
 if (n == 0 && e_exit_forced != 0)
  n = e_exit_forced;
 e_exit_session(n != 0);
 if (n != 0)
 {
  printf("\nError-Exit!   Code: %d!\n", n);
  e_exit_reason_print();
  e_err_save_report();
 }
 exit(n);
}

/**
 * wpe_end_by_default - Finish ending the editor the way the signal would.
 * @sig: the SIGTERM or SIGHUP that asked for the end.
 *
 * The parent (a shell, a session manager) then sees the editor killed by
 * that signal, as it did before the editor learned to save on it.
 */
static void wpe_end_by_default(int sig)
{
 fflush(NULL);
 wpe_end_by_signal(sig);
}

/**
 * wpe_end_run - Run the end the request asked for: save, tell, leave.
 * @sig: the SIGTERM or SIGHUP that asked, or WPE_END_DISPLAY_LOST.
 *
 * The windows with unsaved changes are written to .ESV files and named.  A
 * signal's end finishes the way the signal would; a lost display's end prints
 * the line that says so and exits with code 1.  Never returns.
 */
static void wpe_end_run(int sig)
{
 e_exit_session(1);
 e_exit_reason_print();
 if (sig == WPE_END_DISPLAY_LOST)
 {
  e_display_lost_line();
  e_err_save_report();
  exit(1);
 }
 e_err_save_report();
 wpe_end_by_default(sig);
}

/**
 * wpe_end_on_wake - The fd loop's callback for the end request.
 * @fd: the pipe's read end; @data: unused.
 *
 * Runs wherever the editor waits, a dialog or the debugger included, so a
 * "kill PID", a logout or a closed terminal window ends the editor at once
 * with the windows that had unsaved changes written to .ESV files, which
 * "wpe -r" reopens.  An end already under way (an error exit, the input
 * gone) is left to finish its own save.
 */
static void wpe_end_on_wake(int fd, void *data)
{
 char buf[WPE_CHILD_WAKE_DRAIN];

 (void)data;
 while (read(fd, buf, sizeof buf) > 0)
  ;
 wpe_end_serve();
}

/**
 * wpe_end_serve - Serve the end request now, from the loop that reads the user's keys.
 *
 * What the user gets: a "kill PID", a closed terminal or a logout ends the editor, its unsaved
 * windows saved, before the next key is taken, even while many keys wait (a fast typist, a paste, a
 * key held down).  The end used to be served only when no key was left to read, so a run of keys
 * that took more than the end's five seconds to apply ended the editor with no .ESV file.
 * Does not return when the end was asked for and has not begun; otherwise only the copies made
 * ahead of a Save to a slow folder go, because the editor is back from it.
 */
void wpe_end_serve(void)
{
 int sig = wpe_end_signal;

 if (sig == WPE_END_NONE)
  e_err_save_ahead_drop();
 if (sig == WPE_END_NONE || e_exit_started)
  return;
 if (g_bracketed_paste)
  e_end_cut_paste = 1;              /* a terminal paste is still arriving: the rest is dropped */
 wpe_end_deadline_cancel();         /* the loop took it: the save may take its time */
 wpe_end_run(sig);
}

/* How long the deaf-wait seam sleeps between two looks at the display. */
#define WPE_DEAF_WAIT_NAP_NS 1000000L

/**
 * wpe_test_deaf_wait - Test seam deaf-wait: wait the way a loop with a bug
 * waits, once, at the key loop's turn after the first key.
 *
 * What the tests get: an editor that watches its display (a lost connection
 * is noticed and asks for the end) and never polls the end request's pipe,
 * so only the end's deadline (WpeEndDeadline) can end it.  The first turn,
 * before any key, is left alone so the editor has opened its window and
 * drawn its first frame (the native Wayland window shows only then); the
 * row types one key and waits for the trace line.  Nothing happens unless
 * the guard and the deaf-wait fault are on, so a user's editor never waits
 * here.  Never returns when armed.
 */
void wpe_test_deaf_wait(void)
{
 static int done = 0;
 static int turns = 0;
 struct timespec nap;

 if (done || wpe_test_fault_count(WPE_TEST_FAULT_DEAF_WAIT) <= 0)
  return;
 if (++turns < 2)
  return;
 done = 1;
 wpe_ui_trace("deaf wait entered");     /* the test sends its signal after this line */
 nap.tv_sec = 0;
 nap.tv_nsec = WPE_DEAF_WAIT_NAP_NS;
 for (;;)
 {
  (*e_u_key_take)(WPE_PAINT_ANY_KEY);
  nanosleep(&nap, NULL);
 }
}

/**
 * e_display_lost_exit - End the editor now for a display that is gone.
 *
 * For a display library whose error handler must never return (Xlib older
 * than 1.7 has no exit handler that may): the save and the end that the
 * loop would run at the next wait run here, then the editor exits with code
 * 1.  An end that a SIGTERM or SIGHUP asked for and that has not started is
 * run here the same way, so the user's work is saved whichever came first.
 * When an end is already running, the children it has not ended yet (the
 * debugged program above all) are ended now, so none is left behind.  Never
 * returns.
 */
void e_display_lost_exit(void)
{
 if (!e_exit_started && wpe_end_signal != WPE_END_NONE)
  wpe_end_run(wpe_end_signal);
 wpe_child_end_from_handler();
 wpe_run_folder_end_cut_short();
 exit(1);
}

/**
 * e_mkfilepath - The path of file @fn in folder @dr, in the caller's buffer.
 * @dr/@fn: the folder and the name; @fl/@n: receive the path.
 *
 * Used while a folder is read, to look at each entry through stat.  A path
 * that does not fit leaves @fl empty, so no file but the one meant is looked
 * at.
 * Return: @fl.
 */
char *e_mkfilepath(char *dr, char *fn, char *fl, size_t n)
{
 if (wpe_path_join(fl, n, dr, fn))
  fl[0] = '\0';
 return(fl);
}

int e_compstr(char *a, char *b)
{
 int n, k;
 char *ctmp, *cp;

 if (a[0] == '*' && !a[1])
  return(0);
 if (!a[0] || !b[0])
  return(a[0] - b[0]);
 if (a[0] == '*' && a[1] == '*')
  return(e_compstr(++a, b));
 for (n = a[0] == '*' ? 2 : 1;
   a[n] != '*' && a[n] != '?' && a[n] != '[' && a[n]; n++)
  ;
 if (a[0] == '*')
 {
  n--;
  a++;
  if (a[0] == '?')
  {
   cp = MALLOC((strlen(a)+1)*sizeof(char));
   strcpy(cp, a);
   cp[0] = '*';
   n = e_compstr(cp, ++b);
   FREE(cp);
   return(n);
  }
  else if (a[0] == '[')
  {
   while (*b && (n = e_compstr(a, b)))
    b++;
   return(n);
  }
  ctmp = MALLOC(n+1);
  for (k = 0; k < n; k++)
   ctmp[k] = a[k];
  ctmp[n] = '\0';
  cp = strstr(b, ctmp);
  FREE(ctmp);
  if (cp == NULL)
   return((a[0] - b[0]) ? a[0] - b[0] : -1);
  if (!a[n] && !cp[n])
   return(0);
  if (!a[n])
   return(e_compstr(a-1, cp+1));
  if (!(k = e_compstr(a+n, cp+n)))
   return(0);
  return(e_compstr(a-1, cp+1));
 }
 else if (a[0] == '?')
 {
  n--;  a++;  b++;
 }
 else if (a[0] == '[')
 {
  if (a[1] == '!')
  {
   for (k = 2; a[k] && (a[k] != ']' || k == 2) && a[k] != b[0]; k++)
    if (a[k+1] == '-' && b[0] >= a[k] && b[0] <= a[k+2])
     return(-b[0]);
   if (a[k] != ']')
    return(-b[0]);
   n-=(k+1);  a+=(k+1);  b++;
  }
  else
  {
   for (k = 1; a[k] && (a[k] != ']' || k == 1) && a[k] != b[0]; k++)
    if (a[k+1] == '-' && b[0] >= a[k] && b[0] <= a[k+2])
     break;
   if (a[k] == ']' || a[k] == '\0')
    return(-b[0]);
   for (; a[k] && (a[k] != ']'); k++)
    ;
   n-=(k+1);  a+=(k+1);  b++;
  }
 }
 if (n <= 0)
  return(e_compstr(a, b));
 if ((k = strncmp(a, b, n)) != 0)
  return(k);
 return(e_compstr(a+n, b+n));
}

/* The noun of a refusal when the File Manager lists a folder. */
#define E_FIND_FOLDER_WHAT "folder"

/**
 * e_find_open_folder - Open the folder the File Manager is about to list.
 * @sdir: the folder's name.
 *
 * The folder is opened as a folder and judged on the descriptor, so a name
 * that holds a pipe or a terminal gives an empty list and never a wait.
 * When the opening itself took long the bottom row says the folder is being
 * read, before the first of its names has come.
 * Return: the folder (closedir it), or NULL.
 */
static DIR *e_find_open_folder(const char *sdir)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(E_FIND_FOLDER_WHAT);
 WpeReadOutcome o;
 DIR *dirp = wpe_read_folder(sdir, &ask, &o);

 (void)e_work_step();                    /* a stop stays: the caller's loop asks at its first name */
 return(dirp);
}

/**
 * e_find_entry_is_file - Does the list of files offer this entry?
 * @dirp: the folder being listed; @name: the entry; @sw: bit 2 asks for
 * executable files only.
 *
 * A regular file is offered, and so is a link that points to a non-folder
 * or to nothing (a broken link is still a name the user may want to remove
 * or look at).  Each entry is looked at through the folder's descriptor, so
 * a folder swapped for a link meanwhile is not followed.
 * Return: 1 when the entry belongs in the list, else 0.
 */
static int e_find_entry_is_file(DIR *dirp, const char *name, int sw)
{
 WpeSeen own, target;
 int     has_target;

 if (wpe_read_entry_look(dirp, name, &own) != 0)
  return(0);
 has_target = wpe_read_entry_look_target(dirp, name, &target) == 0;
 if (has_target && wpe_seen_kind(&target) == S_IFDIR)
  return(0);
 if (has_target && wpe_seen_kind(&target) != S_IFREG && wpe_seen_kind(&own) != S_IFLNK)
  return(0);
 if (!has_target && wpe_seen_kind(&own) != S_IFLNK)
  return(0);
 return(!(sw & 2) || (has_target && (wpe_seen_mode(&target) & 0111)));
}

/**
 * e_find_entry_is_folder - Does the list of folders offer this entry?
 * @dirp: the folder being listed; @name: the entry.
 *
 * Only a folder that exists is offered: a link counts when it leads to one.
 * Return: 1 when the entry is a folder, else 0.
 */
static int e_find_entry_is_folder(DIR *dirp, const char *name)
{
 WpeSeen target;

 if (wpe_read_entry_look_target(dirp, name, &target) != 0)
  return(0);
 return(wpe_seen_kind(&target) == S_IFDIR);
}

/**
 * wpe_file_looks_free - Release the looks of a file list.
 * @looks: what e_find_files filled; empty afterwards.
 */
void wpe_file_looks_free(WpeFileLooks *looks)
{
 if (looks == NULL)
  return;
 if (looks->row != NULL)
  FREE(looks->row);
 looks->row = NULL;
 looks->n = 0;
}

/**
 * e_find_look_row - What the File Manager shows of one listed name.
 * @dirp: the folder the list was read from; @name: the entry; @look: receives it.
 *
 * A link shows the file it points to.  A link whose target is gone shows the
 * link itself.  An entry that cannot be looked at shows nothing (known is 0),
 * never another file's numbers.  Both looks are asked of the folder held, so
 * a name that also exists in the working folder is never taken for it.
 */
static void e_find_look_row(DIR *dirp, const char *name, WpeFileLook *look)
{
 look->known = 1;
 if (wpe_read_entry_look_target(dirp, name, &look->seen) == 0)
  return;
 if (wpe_read_entry_look(dirp, name, &look->seen) == 0)
  return;
 look->known = 0;
}

/**
 * e_find_look_rows - Look at every listed name while the folder is still held.
 * @dirp: the folder the list was read from; @df: the list; @looks: receives
 * one look per name, in the list's order (empty when out of memory).
 *
 * Done before the folder is closed, so the sizes and dates the user reads
 * beside a name are those of the folder the list shows, whichever folder the
 * editor is working in.
 */
static void e_find_look_rows(DIR *dirp, const struct dirfile *df, WpeFileLooks *looks)
{
 int i;

 if (df->anz <= 0)
  return;
 looks->row = MALLOC(df->anz * sizeof(WpeFileLook));
 if (looks->row == NULL)
  return;
 for (i = 0; i < df->anz && !e_work_stop(); i++)
  e_find_look_row(dirp, df->name[i], looks->row + i);
 looks->n = i;            /* a stopped list shows no numbers beside the names left unlooked */
}

/* The names of a folder while they are collected, before they are ordered. */
typedef struct {
 char **name;
 int    n;
 int    cap;
} E_NameSet;

#define E_NAMESET_FIRST_CAP 64

/**
 * e_nameset_free - Release every name collected so far.
 * @set: the names; empty afterwards.
 */
static void e_nameset_free(E_NameSet *set)
{
 int i;

 for (i = 0; i < set->n; i++)
  FREE(set->name[i]);
 FREE(set->name);
 set->name = NULL;
 set->n = 0;
 set->cap = 0;
}

/**
 * e_nameset_add - Keep a copy of one more name.
 * @set: the names; @name: the entry's name.
 *
 * The room doubles, so a folder of any size is collected in a few
 * allocations.
 * Return: 0, or -1 when the system has no memory (@set is unchanged).
 */
static int e_nameset_add(E_NameSet *set, const char *name)
{
 size_t size = strlen(name) + 1;
 char  *copy;

 if (set->n == set->cap)
 {
  int    cap = set->cap ? set->cap * 2 : E_NAMESET_FIRST_CAP;
  char **room = REALLOC(set->name, cap * sizeof(char *));

  if (room == NULL)
   return(-1);
  set->name = room;
  set->cap = cap;
 }
 copy = MALLOC(size);
 if (copy == NULL)
  return(-1);
 memcpy(copy, name, size);
 set->name[set->n++] = copy;
 return(0);
}

/**
 * e_nameset_give - Order the collected names and hand them to the list.
 * @set: the names; @df: the list that receives them.
 *
 * The list is whole or empty: when the order cannot be made for want of
 * memory every name is released and @df stays empty.
 * Return: 0, or -1 when out of memory.
 */
static int e_nameset_give(E_NameSet *set, struct dirfile *df)
{
 if (wpe_order_names(set->name, set->n) != 0)
 {
  e_nameset_free(set);
  return(-1);
 }
 df->name = set->name;
 df->anz = set->n;
 set->name = NULL;
 set->n = 0;
 set->cap = 0;
 return(0);
}

struct dirfile *e_find_files(char *sufile, int sw, WpeFileLooks *looks)
{
 char           *sfile, *sdir;
 struct dirfile *df = MALLOC(sizeof(struct dirfile));
 DIR            *dirp;
 struct dirent  *dp;
 E_NameSet       set = { NULL, 0, 0 };
 int             i, n;

 if (looks != NULL)
 {
  looks->n = 0;
  looks->row = NULL;
 }
 df->name = NULL;
 df->anz = 0;
 for (n = strlen(sufile); n >= 0 && sufile[n] != DIRC; n--);
 sfile = sufile + 1 + n;
 if (n <= 0)
 {
  sdir = (char *)WpeMalloc(2 * sizeof(char));
  sdir[0] = n ? '.' : DIRC;
  sdir[1] = '\0';
 }
 else
 {
  sdir = (char *)WpeMalloc((n + 1) * sizeof(char));
  for (i = 0; i < n; i++)
   sdir[i] = sufile[i];
  sdir[n] = '\0';
 }
 if (!(dirp = e_find_open_folder(sdir)))
 {
  FREE(sdir);
  return(df);
 }
 while((dp = readdir(dirp)) != NULL)
 {
  if (e_work_stop())     /* a search the user stopped lists the names read so far */
   break;
  if (!(sw & 1) && dp->d_name[0] == '.' && sfile[0] != '.')
   continue;
  if (!e_compstr(sfile, dp->d_name))
  {
   if (e_find_entry_is_file(dirp, dp->d_name, sw) &&
     e_nameset_add(&set, dp->d_name) != 0)
   {
    e_nameset_free(&set);
    closedir(dirp);
    WpeFree(sdir);
    return(df);
   }
  }
 }
 if (e_nameset_give(&set, df) != 0)
 {
  closedir(dirp);
  WpeFree(sdir);
  return(df);
 }
 if (looks != NULL)
  e_find_look_rows(dirp, df, looks);
 closedir(dirp);
 WpeFree(sdir);
 return(df);
}

struct dirfile *e_find_dir(char *sufile, int sw)
{
 char           *sfile, *sdir;
 struct dirfile *df = MALLOC(sizeof(struct dirfile));
 DIR            *dirp;
 struct dirent  *dp;
 E_NameSet       set = { NULL, 0, 0 };
 int             i, n;

 df->name = NULL;
 df->anz = 0;
 for (n = strlen(sufile); n >= 0 && sufile[n] != DIRC; n--);
 sfile = sufile + 1;
 sfile = sfile + n;
 if (n <= 0)
 {
  sdir = MALLOC(2 * sizeof(char));
  sdir[0] = n ? '.' : DIRC;
  sdir[1] = '\0';
 }
 else
 {
  sdir = MALLOC((n + 1) * sizeof(char));
  for (i = 0; i < n; i++)
   sdir[i] = sufile[i];
  sdir[n] = '\0';
 }
 if (!(dirp = e_find_open_folder(sdir)))
 {
  FREE(sdir);
  return(df);
 }
 while ((dp = readdir(dirp)) != NULL)
 {
  if (e_work_stop())
   break;
  if (!sw && dp->d_name[0] == '.' && sfile[0] != '.')
   continue;
  if (!e_compstr(sfile, dp->d_name) && strcmp(dp->d_name, ".") &&
    strcmp(dp->d_name, ".."))
  {
   /* we accept _only_ real, existing directories */
   if (e_find_entry_is_folder(dirp, dp->d_name) &&
     e_nameset_add(&set, dp->d_name) != 0)
   {
    e_nameset_free(&set);
    closedir(dirp);
    FREE(sdir);
    return(df);
   }
  }
 }
 (void)e_nameset_give(&set, df);
 closedir(dirp);
 FREE(sdir);
 return(df);
}

#include <time.h>

/**
 * e_file_info - One row of the file manager's list: mode, name, size, date.
 * @look: what was looked at of the entry in the folder the list was read
 * from (NULL shows no numbers); @filen: the file's name; @str/@size: the row's buffer and its size
 * (E_FILE_INFO_ROW_SIZE holds any name the system allows); @num: receives
 * the time or the size the list is sorted by, as @sw says.
 *
 * A folder holding a file with a long name is listed like any other: the
 * row is written within @size, never past it.
 */
/* The date and time columns of a row whose time cannot be shown. */
#define E_FILE_INFO_NO_DATE "--.--.----  --.--"

/**
 * e_file_info_no_date - Dashes where a row's date and time would be.
 * @out/@n: receive them; @n is never less than the dashes and their end.
 */
static void e_file_info_no_date(char *out, size_t n)
{
 if (n >= sizeof E_FILE_INFO_NO_DATE)
  memcpy(out, E_FILE_INFO_NO_DATE, sizeof E_FILE_INFO_NO_DATE);
 else if (n > 0)
  out[0] = '\0';
}

/**
 * e_file_info_date - The date and time columns of a File Manager row.
 * @when: the modification time; @known: 0 when the name could not be read;
 * @out/@n: receive the columns.
 *
 * A time the system cannot turn into a calendar date (localtime refuses it)
 * shows dashes, as a name that could not be read does.
 */
static void e_file_info_date(time_t when, int known, char *out, size_t n)
{
 struct tm *ttm = known ? localtime(&when) : NULL;

 if (ttm == NULL
     || wpe_fmt_whole(out, n, "%2.2u.%2.2u.%4.4u  %2.2u.%2.2u", ttm->tm_mday,
                      ttm->tm_mon + 1, ttm->tm_year + 1900, ttm->tm_hour,
                      ttm->tm_min) != WPE_FMT_OK)
  e_file_info_no_date(out, n);
}

/**
 * e_file_info_name_cells - The cells of the name column of a File Manager
 * list that holds the names @names.
 * @names: the list's names; @n: how many.
 *
 * What the user gets: the size and the date stand in one column on every row,
 * whatever the names are made of.  The column is as wide as the longest name,
 * at least E_FILE_INFO_NAME_CELLS and at most E_FILE_INFO_WIDEST_CELLS cells;
 * a name longer than that is cut in its middle with the editor's mark, so its
 * end and its extension stay (see e_file_info).
 * Names are measured in the cells they are drawn in (a letter and its accent
 * are one, a wide letter two, a byte that is no character the four of its
 * \xnn), not in bytes.
 */
int e_file_info_name_cells(char **names, int n)
{
 int i, cells = E_FILE_INFO_NAME_CELLS;

 for (i = 0; i < n; i++)
  if (wpe_fit_cells(names[i]) > cells)
   cells = wpe_fit_cells(names[i]);
 if (cells > E_FILE_INFO_WIDEST_CELLS)
  cells = E_FILE_INFO_WIDEST_CELLS;
 return(cells);
}

/**
 * e_file_info_name - A name as its column shows it, and the blanks after it.
 * @filen: the file's name; @column: the column's cells; @shown: receives the
 * name, WPE_FIT_SIZE(E_FILE_INFO_WIDEST_CELLS) bytes.
 * Return: the blanks that bring the name to the column.
 *
 * A name that does not fit is cut in its middle: two names that differ near
 * their end (report_2025.txt, report_2026.txt) must not read the same.  The
 * whole name of the marked row is on the status row (e_pr_file_window).
 */
static int e_file_info_name(const char *filen, int column, char *shown)
{
 WpeFit fit = wpe_fit_path(shown, WPE_FIT_SIZE(E_FILE_INFO_WIDEST_CELLS),
                           filen, column, 1);

 return(column - fit.cells);
}

char *e_file_info(const WpeFileLook *look, char *filen, char *str, size_t size, int *num, int sw, int column)
{
 char shown[WPE_FIT_SIZE(E_FILE_INFO_WIDEST_CELLS)];
 int pad = e_file_info_name(filen, column, shown);
 const WpeSeen *seen = look != NULL ? &look->seen : NULL;
 char date[sizeof E_FILE_INFO_NO_DATE + 8];
 int known = look != NULL && look->known;
 mode_t mode = known ? wpe_seen_mode(seen) : 0;
 off_t bytes = known ? wpe_seen_size(seen) : 0;
 time_t when = known ? wpe_seen_mtime(seen) : 0;

 e_file_info_date(when, known, date, sizeof date);
 snprintf(str, size, "%c%c%c%c%c%c%c%c%c%c  %s%*s  %6lld  %s",
   known && wpe_seen_kind(seen) == S_IFDIR ? 'd' : '-',
   mode & 0400 ? 'r' : '-',
   mode & 0200 ? 'w' : '-',
   mode & 0100 ? 'x' : '-',
   mode & 040 ? 'r' : '-',
   mode & 020 ? 'w' : '-',
   mode & 010 ? 'x' : '-',
   mode & 04 ? 'r' : '-',
   mode & 02 ? 'w' : '-',
   mode & 01 ? 'x' : '-',
   shown, pad, "",
   (long long) bytes, date);
 if (sw & 1) *num = when;
 else if (sw & 2) *num = bytes;
 return(str);
}

void ini_repaint(ECNT *cn)
{
 e_cls(cn->fb->df.fb, cn->fb->dc);
 e_ini_desk(cn);
}

void end_repaint()
{
   e_refresh();
}

/* The suffix an emergency copy of a window's text carries on disk. */
#define E_RECOVER_SUFFIX ".ESV"

/**
 * e_recover_is_clipboard_copy - Is this emergency copy the clipboard's?
 * @esv_name: the name of the copy on disk, as the folder lists it.
 * Return: 1 for the copy the clipboard left (its name is the clipboard's with
 * the emergency suffix), else 0.
 *
 * What the user gets: after a crash, `wpe -r` puts the clipboard's text back
 * into the clipboard and opens a window for every other copy.  The question
 * is about a file on disk, so it is asked of the name on disk and not of a
 * window the editor has just made from it.  A file of the user's named
 * Buffer leaves the same copy name and is told from the clipboard's by
 * nothing on disk: that is the write owner's to settle.
 */
static int e_recover_is_clipboard_copy(const char *esv_name)
{
 const char *base = strrchr(esv_name, '/');
 size_t len, clip = strlen(BUFFER_NAME);

 base = base ? base + 1 : esv_name;
 len = strlen(base);
 return(len == clip + strlen(E_RECOVER_SUFFIX) &&
        !strncmp(base, BUFFER_NAME, clip) &&
        !strcmp(base + clip, E_RECOVER_SUFFIX));
}

/**
 * e_recover_into_clipboard - Put a recovered clipboard back on the clipboard.
 * @f: the window that read the clipboard's saved copy; it is ended here.
 *
 * What the user gets: after a crash with text on the clipboard, starting the
 * editor with -r in that folder puts the text back on the clipboard and opens
 * no window for it.  The window is ended through its owner and never touched
 * afterwards, so a file named Buffer in the folder cannot make the recovery
 * read freed memory.
 */
static void e_recover_into_clipboard(FENSTER *f)
{
 BUFFER *b = e_window_text(f);

 e_buffer_mark_set(b, E_BUFFER_MARK_BEGIN, 0, 0);
 e_buffer_mark_set(b, E_BUFFER_MARK_END, b->mxlines - 1,
                   wpe_row_len(b, b->mxlines-1));
 e_edt_copy_block(f);
 (void)e_window_close(f);
}

/** The title File > New gives a window: its copies are windows, not versions. */
#define E_RECOVER_UNNAMED_TITLE "Noname"

/** The lowest number a numbered copy carries (NAME.ESV.2). */
#define E_RECOVER_FIRST_NUMBER 2

/**
 * e_recover_original - The file a rescue copy is a copy of, and which copy.
 * @esv: the copy's name (a.c.ESV or a.c.ESV.2); @out: receives the name of
 * the file it is a copy of (a.c); @n: its size.
 * Return: the copy's number, 1 for NAME.ESV, 2 for NAME.ESV.2, and so on; 0
 * when the name is not a rescue copy's (out is then empty).
 *
 * A name that ends in .ESV is the first copy of the name before it, whatever
 * that name is (mount.8.ESV is a copy of mount.8, as every version read it).
 * A number is only read after the ending: NAME.ESV.N, which the editor alone
 * makes.  So the name is read back without a guess.
 */
static int e_recover_original(const char *esv, char *out, size_t n)
{
 size_t len;
 const char *tail;
 char *end;
 long number;

 (void)wpe_fmt_shown(out, n, "%s", esv);
 len = strlen(out);
 if (len > strlen(E_RECOVER_SUFFIX) &&
     strcmp(out + len - strlen(E_RECOVER_SUFFIX), E_RECOVER_SUFFIX) == 0)
 {
  out[len - strlen(E_RECOVER_SUFFIX)] = '\0';
  return(1);
 }
 tail = strrchr(out, '.');
 if (tail == NULL || tail == out || tail[1] == '\0')
  {
   out[0] = '\0';
   return(0);
  }
 number = strtol(tail + 1, &end, 10);
 if (*end != '\0' || number < E_RECOVER_FIRST_NUMBER || number > E_COPY_NAMES_MAX ||
     (size_t)(tail - out) <= strlen(E_RECOVER_SUFFIX) ||
     strncmp(tail - strlen(E_RECOVER_SUFFIX), E_RECOVER_SUFFIX, strlen(E_RECOVER_SUFFIX)) != 0)
 {
  out[0] = '\0';
  return(0);
 }
 out[tail - out - strlen(E_RECOVER_SUFFIX)] = '\0';
 return((int)number);
}

/** e_recover_time - When a rescue copy was written, 0 when it cannot be looked at. */
static time_t e_recover_time(const char *esv)
{
 WpeSeen seen;

 if (wpe_seen_look_name(esv, 0, &seen) != 0)
  return(0);
 return(wpe_seen_mtime(&seen));
}

/**
 * e_recover_is_newest - Is this the newest copy of its file?
 * @files: the copies found; @i: one of them.
 * Return: 1 when no other copy of the same file is newer (a tie goes to the
 * higher number), so -r offers it first and names the others.
 */
static int e_recover_is_newest(const struct dirfile *files, int i)
{
 char mine[WPE_PATH_SIZE], other[WPE_PATH_SIZE];
 int my_number = e_recover_original(files->name[i], mine, sizeof mine);
 time_t my_time = e_recover_time(files->name[i]);
 int j;

 for (j = 0; j < files->anz; j++)
 {
  int number;
  time_t then;

  if (j == i)
   continue;
  number = e_recover_original(files->name[j], other, sizeof other);
  if (strcmp(mine, other) != 0)
   continue;
  then = e_recover_time(files->name[j]);
  if (then > my_time || (then == my_time && number > my_number))
   return(0);
 }
 return(1);
}

/** The room for the sentence that names the copies -r left alone. */
#define E_RECOVER_OLDER_SAY (WPE_PATH_SIZE + 64)

/**
 * e_recover_say_older - Name the older copies that no window was opened for.
 * @f: the last window opened; @older: their names, separated by spaces.
 *
 * What the user gets: -r brings back the newest rescue copy of each file and
 * says which older ones stand beside it, so none is lost from sight.  They
 * stay on disk until the user opens them and saves or discards their text.
 */
static void e_recover_say_older(FENSTER *f, const char *older)
{
 e_status_say_until_key(f, older);
}

int e_recover(ECNT *cn)
{
 struct dirfile *files;
 FENSTER *f = NULL;
 char older[E_RECOVER_OLDER_SAY];
 WpeFmtText older_text;
 int older_count = 0;
 int i;

 wpe_fmt_begin_shown(&older_text, older, sizeof older);
 wpe_fmt_add(&older_text, "Older rescue copies, not opened:");
 files = e_find_files("*.ESV*", 1, NULL);     /* NAME.ESV and NAME.ESV.2 */
 for (i = 0; i < files->anz; i++)
 {
  time_t copy_time = e_recover_time(files->name[i]);
  char original[WPE_PATH_SIZE];
  int unnamed;

  if (e_recover_original(files->name[i], original, sizeof original) == 0)
   continue;                    /* the pattern also lists names that are no copy's */
  /* Windows with no name are not versions of one file: every copy is a
     window of its own, so every one is opened. */
  unnamed = (strcmp(original, E_RECOVER_UNNAMED_TITLE) == 0);
  if (!unnamed && !e_recover_is_newest(files, i))
  {
   wpe_fmt_add(&older_text, " %s", files->name[i]);
   older_count++;
   continue;
  }
  if (e_edit(cn, files->name[i]) != 0)
   continue;                    /* not opened: no window of it to recover into */
  f = cn->f[cn->mxedt];
  (void)e_recover_original(files->name[i], original, sizeof original);
  f->datnam[strlen(original)] = '\0';     /* the name is the copy's, cut after the file's name */
  /* The window read the .ESV copy (e_edit took its identity): that is the
     copy its close may remove, and only after the user dealt with the
     recovered text.  The window has not seen the file under the original
     name: it holds no identity for it, so its first save asks when a file
     stands there, and does not when none does. */
  wpe_write_identity_set(&f->copies.esv, &f->file_id);
  f->copies.esv_time = copy_time;
  {
   const char *leaf = strrchr(files->name[i], '/');
   char *whole = e_mkfilename(f->dirct, (char *)(leaf ? leaf + 1 : files->name[i]));

   f->copies.esv_path[0] = '\0';
   if (whole != NULL)
    (void)WPE_FMT_SHOWN(f->copies.esv_path, "%s", whole);
   FREE(whole);
  }
  wpe_write_identity_forget(&f->file_id);
  f->file_gen = 0;
  f->file_hash = 0;                  /* the digest e_edit took was the copy's, not the file's */
  if (unnamed)
   wpe_write_window_set_unnamed(f);  /* its first save asks for a name, as File > New's does */
  if (e_recover_is_clipboard_copy(files->name[i]))
  {
   e_recover_into_clipboard(f);
   continue;                    /* the window is gone: nothing below touches it */
  }
  f->save = 1;
#ifdef PROG
  if (WpeIsProg())
  {
   if (f->c_sw)
    FREE(f->c_sw);
   e_add_synt_tl(f->datnam, f);
   /* e_add_synt_tl only makes the array: fill it, so every row is
      painted as the same text is painted after opening the file. */
   sc_txt_1(f);
  }
#endif
  if ((f->ed->edopt & ED_ALWAYS_AUTO_INDENT) ||
    ((f->ed->edopt & ED_SOURCE_AUTO_INDENT) && f->c_st)) 
   f->flg = 1;
 }
 if (older_count > 0 && f != NULL && wpe_fmt_end(&older_text, NULL) != WPE_FMT_FAILED)
  e_recover_say_older(f, older);
 freedf(files);
 return(0);
}

#define E_T_COLOR_PICKER_W 15
#define E_T_COLOR_PICKER_H 9
#define E_T_COLOR_PICKER_FROM_PARENT 41
#define E_T_COLOR_PICKER_TOP 2
#define E_T_COLOR_PREVIEW_INSET 1

typedef struct
{
 WpeBox *parent;
 FENSTER *f;
 int md;
 int sw;
 int fb;
} E_T_COLOR_PICKER;

/**
 * e_t_color_refresh - Derive the terminal picker's corner from its parent.
 * @box: the nested picker, placed after the parent on every resize.
 *
 * Keeping the request relative to the parent preserves the original picker
 * layout while preventing coordinates from the old screen from being reused.
 */
static void e_t_color_refresh(WpeBox *box)
{
 E_T_COLOR_PICKER *s = box->self;

 box->place.x_hint = s->parent->at.bx_right - E_T_COLOR_PICKER_FROM_PARENT;
 box->place.y_hint = s->parent->at.bx_top + E_T_COLOR_PICKER_TOP;
}

/**
 * e_t_color_paint - Paint terminal attributes and the parent's live example.
 * @box: the placed picker.
 */
static void e_t_color_paint(WpeBox *box)
{
 E_T_COLOR_PICKER *s = box->self;

 e_pr_t_col_kasten(box->at.bx_left, box->at.bx_top,
                   s->fb, s->fb, s->f, 1);
 e_pr_ed_beispiel(s->parent->at.bx_left + E_T_COLOR_PREVIEW_INSET,
                  s->parent->at.bx_top + E_T_COLOR_PREVIEW_INSET,
                  s->f, s->sw, s->md);
}

/**
 * e_t_color_draw - Draw the terminal picker and save its current background.
 * @box: the picker placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn e_t_color_draw(WpeBox *box)
{
 E_T_COLOR_PICKER *s = box->self;

 if (wpe_box_frame(box, "Colors", s->f->fb->fs.fb, s->f->fb->fs.fb,
                   s->f->fb->fs.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 e_t_color_paint(box);
 return WPE_BOX_DRAWN;
}

/**
 * e_t_color_close - Restore the terminal picker and leave the owner's stack.
 * @box: the picker; its background is restored only if still current.
 */
static void e_t_color_close(WpeBox *box)
{
 if (box->pic != NULL)
  e_close_view(box->pic, 1);
 box->pic = NULL;
 wpe_box_close(box);
}

/**
 * e_frb_t_menue - Choose a terminal attribute in the colour editor.
 * @sw: the selected entry; @parent: the editor underneath; @f: its window;
 * @md: the colour section.
 *
 * A resize redraws the editor and then this picker, so neither the attribute
 * list nor the parent's example remains at its old fixed screen position.
 */
int e_frb_t_menue(int sw, struct WpeBox *parent, FENSTER *f, int md)
{
 COLOR *frb = &(f->fb->er);
 E_T_COLOR_PICKER s;
 WpeBox box;
 int i, j, y, c=1, fsv;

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
 s.fb = fsv;
 if (s.fb == 0) y = 0;
 else
  for (y = 1, j = s.fb; j > 1; y++)
   j /= 2;
 box.what = "the colour picker";
 box.self = &s;
 box.refresh = e_t_color_refresh;
 box.draw = e_t_color_draw;
 box.place.anchor = WPE_BOX_HINTED;
 box.place.w = E_T_COLOR_PICKER_W;
 box.place.h = E_T_COLOR_PICKER_H;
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
  else if (c == CDO) y = y < 6 ? y + 1 : 0;
  else if (c == CUP) y = y > 0 ? y - 1 : 6;
  if (y == 0) s.fb = 0;
  else
   for (i = 1, s.fb = 1; i < y; i++)
    s.fb *= 2;
  frb[sw] = e_n_clr(s.fb);
  e_t_color_paint(&box);
#if  MOUSE
  if ((c=wpe_paint_modal_getch()) == -1)
   c = e_opt_ck_mouse(box.at.bx_left, box.at.bx_top, md);
#else
  c = wpe_paint_modal_getch();
#endif
 } while (c != WPE_ESC && c != WPE_CR);
 if (c == WPE_ESC) frb[sw] = e_n_clr(fsv);
 e_t_color_close(&box);
 return(frb[sw].fb);
}

/*   draw colors box  */
void e_pr_t_col_kasten(int xa, int ya, int x, int y, FENSTER * f, int sw)
{
 int rfrb, xe = xa + 14, ye = ya + 8;

 if (x == 0) y = 0;
 else
  for (rfrb = x, y = 1; rfrb > 1; y++)
   rfrb /= 2;
 rfrb = sw == 0 ? f->fb->nt.fb : f->fb->fs.fb;
 if (sw == 0)
  e_std_rahmen(xa, ya, xe, ye, "Colors", 0, rfrb, 0);
/*     e_pr_str((xa+xe-8)/2, ya, "Colors", rfrb, 0, 1, 
                                        f->fb->ms.f+16*(rfrb/16), 0);
*/
 e_pr_nstr(xa+2, ya+1, xe-xa-1, "A_NORMAL   ", 0, 0);
 e_pr_nstr(xa+2, ya+2, xe-xa-1, "A_STANDOUT ", A_STANDOUT, A_STANDOUT);
 e_pr_nstr(xa+2, ya+3, xe-xa-1, "A_UNDERLINE", A_UNDERLINE, A_UNDERLINE);
 e_pr_nstr(xa+2, ya+4, xe-xa-1, "A_REVERSE  ", A_REVERSE, A_REVERSE);
 e_pr_nstr(xa+2, ya+5, xe-xa-1, "A_BLINK    ", A_BLINK, A_BLINK);
 e_pr_nstr(xa+2, ya+6, xe-xa-1, "A_DIM      ", A_DIM, A_DIM);
 e_pr_nstr(xa+2, ya+7, xe-xa-1, "A_BOLD     ", A_BOLD, A_BOLD);

 fk_locate(xa+4, ya + y + 1);
}

