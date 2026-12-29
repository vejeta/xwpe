/* we_places.h -- where the editor's own places are.

   One owner of "where is this user's home, state folder and configuration
   folder".  A place is an absolute path or there is none: it is never
   relative and never the folder the editor was started in, which may belong
   to a repository the user only cloned.  Every other file asks here instead
   of reading HOME, XDG_STATE_HOME or XDG_CONFIG_HOME itself
   (tests/check-write-owner.sh keeps it so).

   Plain C: <stddef.h> and we_path.h only, so a unit test links it with
   we_path.c and nothing of the editor. */
#ifndef WE_PLACES_H
#define WE_PLACES_H

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* The judge of a folder the editor keeps its own files in: a folder of this
   user that group and others cannot write.  One predicate for the owner of
   the editor's own folders (we_write.c), the start-command store and the
   crash handler, which cannot call more than a signal handler may. */
static inline int wpe_own_dir_mine_alone(const struct stat *st)
{
 return S_ISDIR(st->st_mode) && st->st_uid == geteuid() &&
        (st->st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

/* The test seam no-passwd-home (we_testseam.h) makes the password-file step
   answer "none".  It can only remove a place, never add one, so it cannot
   weaken a guard; a row that removes HOME needs it so that it never resolves
   the home of the user running the tests.  Under the seam the user-database
   home is also gone from startplan_is_users_startup, which compares a
   folder's start-up file with that home as well as with $HOME. */

/* The name of the editor's folder below a base folder of the user's. */
#define WPE_PLACES_SUBDIR "xwpe"

/* The note a migration leaves in the old folder (two %s: the new option
   file, then the old folder's name).  Kept here with the other words that
   name the user's places. */
#define WPE_PLACES_MOVED_NOTE_FMT \
 "xwpe now stores its files following the XDG Base Directory specification.\n" \
 "Your settings were copied automatically:\n\n" \
 "  configuration : %s\n" \
 "  runtime state : $XDG_STATE_HOME/xwpe/  (default ~/.local/state/xwpe/)\n\n" \
 "This directory (~/%s) is kept only as a backup and is no longer read.\n" \
 "You can delete it once the new location works for you.\n"

/* The user's home folder: $HOME when it is an absolute path, else the home
   of the password file's entry of geteuid() when that is absolute, else
   none.  0 with @buf filled, -1 when there is none or it does not fit. */
int wpe_user_home(char *buf, size_t n);

/* The home the user database gives for geteuid() when it is absolute, for
   code that compares it with $HOME on purpose (a tool that takes its home
   from the database whatever $HOME says).  0 with @buf filled, or -1. */
int wpe_user_database_home(char *buf, size_t n);

/* <home>/.xwpe, where older editors kept their settings; only the migration
   to the XDG folders reads it.  0, or -1 when there is no home folder. */
int wpe_legacy_dir(char *buf, size_t n);

/* $XDG_STATE_HOME/xwpe when that variable is absolute, else
   <home>/.local/state/xwpe.  Not made here.  0, or -1 when there is no place. */
int wpe_state_dir(char *buf, size_t n);
/* <home>/.local/state/xwpe, whatever that variable says: older conversations are still there. */
int wpe_home_state_dir(char *buf, size_t n);

/* $XDG_CONFIG_HOME/xwpe when that variable is absolute, else
   <home>/.config/xwpe.  Not made here.  0, or -1 when there is no place. */
int wpe_config_dir(char *buf, size_t n);
/* <@home>/.config, the configuration folder of programs that do not follow XDG_CONFIG_HOME.  0, or -1. */
int wpe_config_base_below(const char *home, char *buf, size_t n);

/* The one hash that names a file below one of the editor's own folders by
   the place it belongs to: djb2 (h * 33 + c) over @text, a folder's or a
   project file's path.  The name is a decimal number, so it is a leaf the
   write owner accepts, and a conversation and a note of the same place are
   found by the same name.  A hash can collide: whoever reads such a file
   keeps the place it was written for inside it and compares, so two places
   whose names hash alike never read each other's file.  5381 for no text. */
unsigned long wpe_place_hash(const char *text);

/* One of the four XDG base folders (config, data, state, cache) of @home, from
   its variable first when @use_env and absolute.  0, or -1 when none. */
#define WPE_XDG_CONFIG 0
#define WPE_XDG_DATA   1
#define WPE_XDG_STATE  2
#define WPE_XDG_CACHE  3
#define WPE_XDG_BASES  4
int wpe_xdg_base(int which, const char *home, int use_env, char *buf, size_t n);

/* The folder the editor makes its temporary folder in: $TMPDIR, with its links
   resolved, when it is absolute and every folder on the way is a folder of
   this user or root and safe to share (not writable by others, or by a group
   other than the user's private one, without the sticky bit); else /tmp.
   0 for $TMPDIR taken or none set,
   WPE_TMP_BASE_REFUSED with /tmp when a set $TMPDIR was given up, -1 when it
   does not fit. */
#define WPE_TMP_BASE_TAKEN   0
#define WPE_TMP_BASE_REFUSED 1
int wpe_tmp_base(char *buf, size_t n);
/* The same, and when the answer is WPE_TMP_BASE_REFUSED *why gets one of these
   words, or the system's own text (strerror) when it could not look at a
   folder (the check that refused; never a path).  @why may be NULL. */
#define WPE_TMP_WHY_RELATIVE     "relative path"
#define WPE_TMP_WHY_TOO_LONG     "too long"
#define WPE_TMP_WHY_NOT_FOLDER   "not a folder"
#define WPE_TMP_WHY_OWNER        "owner is neither you nor root"
#define WPE_TMP_WHY_OTHERS_WRITE "others can write"
#define WPE_TMP_WHY_GROUP_WRITE  "a group can write"
#define WPE_TMP_WHY_NOT_WRITABLE "not writable"
int wpe_tmp_base_why(char *buf, size_t n, const char **why);
/* Why can somebody else put a file of their own at or in @real, a path with its links resolved?  NULL when
   nobody but the user and root can, else a text that begins "others can" or the like, fit to follow "because ".
   Stricter than the folder for temporary files: a folder others can write counts also with the sticky bit. */
const char *wpe_places_planting_refusal(const char *real);
/* Does @entry, "NAME=value" of an environment, name the folder of the user's own settings by a path that is not
   whole?  1 or 0.  The editor takes such a value for none; another program would look in the folder it runs in. */
int wpe_places_relative_home(const char *entry);
/* Does @map, the text of /proc/self/uid_map, name every account there is, in one line or in several?  1 or 0.
   Where it does, an owner shown as nobody is that account; where not, it may be any account outside. */
int wpe_places_map_names_everybody(const char *map);
/* What $TMPDIR says, word for word, "" when it is not set: for the line that tells the user why it was not
   taken, never a folder to use (wpe_tmp_base answers that). */
const char *wpe_tmp_named(void);
/* Can the user of the editor change anything of @path: a file or folder of theirs, or one they may write (the
   deepest part that exists, and every folder from the root down to it, are judged)?  0 when they can, or when
   it cannot be told; 1 when no part of it is theirs to change, as a system's file in a folder only others write. */
int wpe_places_user_cannot_write(const char *path);
int wpe_tmp_fallback(char *buf, size_t n);   /* the folder of last resort ("/tmp"): 0, or -1 */

/* The editor's private folder of this run (made new at every start, 0700,
   below wpe_tmp_base, and removed at the end).  we_rundir.c makes it and names
   it once; nothing else resolves it.  wpe_run_dir_set copies @path (called by
   we_rundir.c and by the unit tests only); wpe_run_dir gives it back: 0, or
   -1 when none was named. */
void wpe_run_dir_set(const char *path);
int wpe_run_dir(char *buf, size_t n);

#endif
