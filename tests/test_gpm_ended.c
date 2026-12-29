/* test_gpm_ended.c -- the console mouse's callback: its buttons, and the end
 * of gpmd.
 *
 * Links we_gpm.c with a stand-in for libgpm and for the editor's loop.  When
 * the mouse server's connection ends, libgpm closes the descriptor and
 * Gpm_GetEvent answers 0: the loop must stop watching it, or the callback is
 * called for ever and may watch a descriptor number the process reuses.
 */
#include "config.h"

#ifndef HAVE_LIBGPM
#include <stdio.h>

int main(void)
{
 printf("SKIP: built without libgpm\n");
 return 77;
}
#else

#include <stdio.h>
#include <string.h>
#include <gpm.h>

#include "edit.h"
#include "we_fdloop.h"
#include "linebuf.h"

#define MOUSE_FD 9

struct mouse e_mouse;

int gpm_flag, gpm_ctlfd, gpm_fd = MOUSE_FD, gpm_hflag, gpm_morekeys;
int gpm_zerobased, gpm_consolefd;
unsigned char _gpm_buf[8];
unsigned short *_gpm_arg;
Gpm_Handler *gpm_handler;

static int fails;
static int answer;           /* what Gpm_GetEvent says next */
static int event_type;       /* the event it gives: GPM_DOWN, GPM_UP... */
static int event_buttons;    /* and the buttons it names */
static int unwatched;        /* wpe_fd_del calls */
static int unwatched_fd;

int Gpm_Open(Gpm_Connect *c, int f) { (void)c; (void)f; return 0; }
int Gpm_Close(void) { return 0; }
char *Gpm_GetServerVersion(int *w) { (void)w; return NULL; }
int Gpm_GetSnapshot(Gpm_Event *e) { (void)e; return 0; }
void e_fd_hold_wait(int fd, int ms) { (void)fd; (void)ms; }
int WpeTermGpmWatched(void) { return 0; }
int WpeTermHoldWalkRan(void) { return 0; }
int wpe_fd_mute(int fd) { (void)fd; return 0; }
void wpe_fd_unmute(int fd, int events) { (void)fd; (void)events; }
int wpe_fd_readable_now(int fd) { (void)fd; return 0; }

/* The terminal reader holds a key it has read and not yet taken. */
static int key_read_ahead;
int WpeTermKeyWaiting(void) { return key_read_ahead; }

int Gpm_GetEvent(Gpm_Event *e)
{
 memset(e, 0, sizeof *e);
 e->type = event_type;
 e->buttons = (unsigned char)event_buttons;
 return answer;
}

void wpe_fd_del(int fd)
{
 unwatched++;
 unwatched_fd = fd;
}

void WpeGpmReadable(int fd, void *data);

static void chk(const char *what, int got, int want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %d want %d\n", what, got, want);
  fails++;
 }
}

extern int g_gpm_click_pending;

/* One event of the console's mouse: what the reader of keys gets for it, as
   the pressed button in the editor's order (left 1, middle 2, right 4). */
static int given_for(int type, int buttons)
{
 answer = 1;
 event_type = type;
 event_buttons = buttons;
 g_gpm_click_pending = 0;
 WpeGpmReadable(MOUSE_FD, NULL);
 return g_gpm_click_pending;
}

/* Each button is its own, once for each press; a move and a release, whose
   event names the button that came up, are nothing. */
static void the_buttons_are_told_apart(void)
{
 int level[4];

 chk("a middle press", given_for(GPM_DOWN, GPM_B_MIDDLE), 2);
 chk("a middle button that moves", given_for(GPM_DRAG, GPM_B_MIDDLE), 0);
 WpeGpmMouse(level);
 chk("a held middle button", level[1], 2);
 chk("a middle release", given_for(GPM_UP, GPM_B_MIDDLE), 0);
 WpeGpmMouse(level);
 chk("nothing is held after it", level[1], 0);
 chk("the click has no button left", e_mouse.b, 0);
 chk("a right press", given_for(GPM_DOWN, GPM_B_RIGHT), 4);
 WpeGpmMouse(level);
 chk("a held right button", level[1], 4);
 chk("a right release", given_for(GPM_UP, GPM_B_RIGHT), 0);
 chk("a left press", given_for(GPM_DOWN, GPM_B_LEFT), 1);
 chk("a right press beside it", given_for(GPM_DOWN, GPM_B_LEFT | GPM_B_RIGHT), 4);
 chk("its release", given_for(GPM_UP, GPM_B_RIGHT), 0);
 WpeGpmMouse(level);
 chk("the left button is still held", level[1], 1);
 chk("the left release", given_for(GPM_UP, GPM_B_LEFT), 0);
 chk("a second left press", given_for(GPM_DOWN, GPM_B_LEFT), 1);
 chk("a press whose release was lost", given_for(GPM_DOWN, GPM_B_LEFT), 1);
 chk("a move with no button", given_for(GPM_MOVE, 0), 0);
 chk("lets all go", e_mouse.b, 0);
}

int main(void)
{
 static unsigned short pointer_args[8];

 _gpm_arg = pointer_args;          /* what the pointer drawing writes into */
 gpm_consolefd = -1;
 the_buttons_are_told_apart();
 answer = 1;
 WpeGpmReadable(MOUSE_FD, NULL);
 chk("an event leaves the descriptor watched", unwatched, 0);

 answer = -1;
 WpeGpmReadable(MOUSE_FD, NULL);
 chk("an interrupted read leaves the descriptor watched", unwatched, 0);

 answer = 0;
 WpeGpmReadable(MOUSE_FD, NULL);
 chk("the end of the mouse server takes the descriptor off the loop",
     unwatched, 1);
 chk("it is the connection's descriptor that goes", unwatched_fd, MOUSE_FD);
 chk("a hold with no key typed goes on", WpeGpmHoldWait(0) != E_HOLD_WAKE_KEY, 1);
 key_read_ahead = 1;
 chk("a key the reader already holds ends a hold", WpeGpmHoldWait(0),
     E_HOLD_WAKE_KEY);
 if (!fails)
  printf("PASS: the console mouse tells its buttons apart and stops being watched when gpmd ends\n");
 return fails != 0;
}
#endif
