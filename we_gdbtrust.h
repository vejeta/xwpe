/* we_gdbtrust.h -- which folders of the user's own gdb set-up are trusted in the editor too.
 *
 * gdb runs the scripts it finds beside a program or a library only in the
 * folders its auto-load safe-path names.  The editor pins that list to gdb's
 * own default, so a project the user downloaded runs nothing by being opened.
 * The user's own entries (printers they keep in a folder of theirs and trust
 * in ~/.gdbinit) are given back here, one by one: an entry is admitted only
 * when nothing of the project can lie in it and nobody else can put a script
 * there.  Any other entry is left out, and the user is told why.
 *
 * The judge reads the file system and no editor state: the C test links it
 * with the start plan's owner.
 */
#ifndef WE_GDBTRUST_H
#define WE_GDBTRUST_H

#include <stddef.h>

#include "we_path.h"
#include "we_startplan.h"

/* The most folders a judgement is made against; with more nothing is admitted. */
#define WPE_GDBTRUST_GROUND_MAX 32
/* The most entries of the user's one start is given. */
#define WPE_GDBTRUST_MAX 16

/* The folders a project's files may lie in, each with its links resolved. */
typedef struct {
 char home[WPE_PATH_SIZE];   /* the user's HOME as it is written, "" for none        */
 char home_real[WPE_PATH_SIZE]; /* and resolved                                      */
 char *folder[WPE_GDBTRUST_GROUND_MAX];
 int n;
 int unsure;                 /* a folder could not be told or kept: admit nothing    */
} WpeGdbGround;

/* What the judge says of one entry. */
#define WPE_GDBTRUST_ADMITTED 0
#define WPE_GDBTRUST_LEFT_OUT 1  /* and *why says why                                 */
#define WPE_GDBTRUST_NOTHING  2  /* gdb's own entry, or nothing is there: say nothing */

void wpe_gdbtrust_ground_start(WpeGdbGround *g, const char *home);
void wpe_gdbtrust_ground_add(WpeGdbGround *g, const char *folder);
void wpe_gdbtrust_ground_add_file(WpeGdbGround *g, const char *file, const char *dir);
void wpe_gdbtrust_ground_free(WpeGdbGround *g);
int wpe_gdbtrust_judge(const WpeGdbGround *g, const char *entry, char *real, size_t n,
                       const char **why);
int wpe_gdbtrust_answer(const char *said, char *list, size_t n);
const char *wpe_gdbtrust_list(const char *home);
int wpe_gdbtrust_first_time(const char *entry);
void wpe_gdbtrust_admit(WpeStartPlan *p, const WpeGdbGround *g, const char *list);

#endif
