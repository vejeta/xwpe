/* test_gpm_ended.c -- the console mouse's callback and the end of gpmd.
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

int main(void)
{
 static unsigned short pointer_args[8];

 _gpm_arg = pointer_args;          /* what the pointer drawing writes into */
 gpm_consolefd = -1;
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
  printf("PASS: the console mouse stops being watched when gpmd ends\n");
 return fails != 0;
}
#endif
