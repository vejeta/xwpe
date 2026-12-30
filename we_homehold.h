/* we_homehold.h -- what a command may not write when the workspace is the user's home.
 *
 * A home is not a project: the shell, the login and the desktop run files of
 * it by themselves.  A command of the assistant that could write one of them
 * would have its text run outside the sandbox at the next login.  This is the
 * one owner of which places those are.  The sandbox's view, the dial and the
 * judge of the editor's own writes ask here, so they cannot differ.
 *
 * The rule is by shape: the top of the home is held, so nothing whose name
 * begins with a dot can be written or made, whether it exists or not, and the
 * other entries that exist are opened one by one.  Below those, what a start
 * file leads to stays held as well: the target of a link, a file or a PATH
 * folder it names, and the PATH folders of the editor's own environment. */
#ifndef WE_HOMEHOLD_H
#define WE_HOMEHOLD_H

#include "we_contain.h"

/* What a workspace folder is to the user's home. */
#define WPE_HOME_HOLD_NONE   0   /* a project folder: nothing here applies */
#define WPE_HOME_HOLD_ITSELF 1   /* the home, or a folder above it */
#define WPE_HOME_HOLD_PART   2   /* a folder of the home whose files start by themselves (~/.config, ~/bin) */

#define WPE_HOME_HOLD_WHY_MAX 320

/* What is held and what is open below such a workspace, at real paths. */
typedef struct {
 WpeContainList held;    /* read-only, the workspace's own top the first of them */
 WpeContainList writable; /* the entries of the top that a command may change */
 int whole;              /* something could not be followed to its end, so nothing is open */
 char why[WPE_HOME_HOLD_WHY_MAX];   /* with @whole: what it was, in words */
} WpeHomeHold;

/* What the last look said, for the user and the model (wpe_home_hold_note). */
#define WPE_HOME_HOLD_SAY_NOTHING 0   /* the workspace is no home */
#define WPE_HOME_HOLD_SAY_TOP     1   /* the top is fixed, the rest is open */
#define WPE_HOME_HOLD_SAY_CLOSED  2   /* nothing can be written, and why */

int  wpe_home_hold_kind(const char *root);
int  wpe_home_hold_make(const char *root, WpeHomeHold *h);
int  wpe_home_hold_names(const char *root, const char *path);
int  wpe_home_hold_keeps(const char *root, const char *path);
int  wpe_home_hold_feeds(const char *root, char *which, size_t n);
void wpe_home_hold_note_forget(void);
int  wpe_home_hold_note(char *buf, size_t n);
void wpe_home_hold_free(WpeHomeHold *h);

#endif
