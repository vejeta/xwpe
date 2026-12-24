/* we_contain_face_hooks.c -- the editor's side of the write owner, for a program with no editor.
 *
 * xwpe-contain holds a lane's command with the owner the editor uses (we_contain.c).  That owner
 * links the write owner (we_write.c), whose questions to a window, a message box and the mouse
 * have no one to ask here: the lane has no window, and what the owner writes (the journals of the
 * editor's own runs) is never written for a lane.  Each answer below is the one "nothing to ask"
 * gives: no window, no emergency save, no mouse shape, no buffer to write.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "edit.h"
#include "we_fmt.h"

/** face_no_shape - There is no pointer to change the shape of. */
static void face_no_shape(WpeMouseShape s)
{
 (void)s;
}

/** face_no_shape_restore - There is no pointer shape to give back. */
static void face_no_shape_restore(void)
{
}

/* The write owner changes the pointer around a question and a long write without asking whether
   there is one: a NULL here ended the lane in a crash on the first question it could not ask. */
void (*WpeMouseChangeShape)(WpeMouseShape s) = face_no_shape;
void (*WpeMouseRestoreShape)(void) = face_no_shape_restore;

/** e_emergency_save_running - No editor is saving: a lane has none. */
int e_emergency_save_running(void)
{
 return 0;
}

/** e_switch_window - There is no window to raise. */
void e_switch_window(int num, FENSTER *f)
{
 (void)num;
 (void)f;
}

/** e_status_say_until_key - There is no status line to say it on. */
void e_status_say_until_key(FENSTER *f, const char *t)
{
 (void)f;
 (void)t;
}

/** e_message - There is no dialog to ask: the answer is "no", so nothing is done on a question nobody saw. */
int e_message(int sw, char *s, FENSTER *f)
{
 (void)sw;
 (void)s;
 (void)f;
 return 'N';
}

/** e_message_default_no - The same: nobody is asked, nothing is done. */
int e_message_default_no(char *s, FENSTER *f)
{
 return(e_message(1, s, f));
}

/** e_eol_nul_sentence - The sentence about an end of line the owner never writes here. */
void e_eol_nul_sentence(int count, char *buf, size_t size)
{
 (void)count;
 wpe_fmt_shown(buf, size, "nul");
}

/** e_eol_write - No buffer is written by a lane. */
int e_eol_write(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final)
{
 (void)fp;
 (void)b;
 (void)ya;
 (void)xa;
 (void)ye;
 (void)xe;
 (void)keep_final;
 return 0;
}

/** e_eol_write_summed - No buffer is written by a lane. */
int e_eol_write_summed(FILE *fp, BUFFER *b, int ya, int xa, int ye, int xe, int keep_final,
                       void *sum)
{
 (void)sum;
 return(e_eol_write(fp, b, ya, xa, ye, xe, keep_final));
}

/** e_mkfilename - A folder and a file name joined; malloc'd, NULL when out of memory. */
char *e_mkfilename(char *dr, char *fn)
{
 size_t room = strlen(dr) + strlen(fn) + 2;
 char *joined = malloc(room);

 if (joined)
  wpe_fmt_shown(joined, room, "%s/%s", dr, fn);
 return joined;
}

/** e_bakfilename - The name of a backup: the file's own, no backup is made here. */
char *e_bakfilename(char *s)
{
 return strdup(s);
}
