/* we_ai_ckfolder.h -- how long a checkpoint's folder below the state folder lives.

   The assistant's checkpoint keeps copies of the user's files in
   <state>/checkpoints/<time>-<pid>, so a review can put them back.  Each such
   folder carries a small record (a journal kind of its own, we_journal.h)
   that names the editor that made it, by pid, start time and boot, and says
   whether something is still waiting for the user: changes not yet reviewed
   (the folder is "unreviewed") or nothing (it is "settled").

   At the end of an editor the folder of a settled checkpoint is removed; one
   with unreviewed changes stays.  At a start, the folders of editors that are
   gone are looked at: a settled one is removed, an unreviewed one stays for
   WPE_CKF_KEEP_DAYS days and is named to the assistant's pane once.  A folder
   of an editor that still runs is never touched, and a folder whose record
   cannot be read or is not this version's is left as it is: in doubt it
   stays.  Nothing is removed through a link.

   Plain C with the journal, the tree drop and the places owners, so a unit
   test links it with those. */
#ifndef WE_AI_CKFOLDER_H
#define WE_AI_CKFOLDER_H

#include <stddef.h>
#include <time.h>

/** The folder below the state folder that holds the checkpoints' folders. */
#define WPE_CKF_SUB        "checkpoints"
/** The record's name inside a checkpoint's folder, and its journal kind and version. */
#define WPE_CKF_RECORD     "owner.rec"
#define WPE_CKF_KIND       "ckdir"
#define WPE_CKF_VERSION    "1"
/** How long a folder with unreviewed changes stays after its editor is gone. */
#define WPE_CKF_KEEP_DAYS  30
#define WPE_CKF_SECONDS_PER_DAY 86400L
/** The most unreviewed folders a start names; the others are kept and counted in the last one's line. */
#define WPE_CKF_LEFT_MAX   8

/** What waits for the user in a checkpoint's folder. */
typedef enum {
 WPE_CKF_UNREVIEWED,    /* changes the user has not answered, or nobody can tell */
 WPE_CKF_SETTLED        /* the review was answered or found nothing: the copies serve nothing more */
} WpeCkfState;

/**
 * wpe_ckf_mark - Write the record of a checkpoint's folder, as this editor.
 * @leaf: the folder below the state folder ("checkpoints/<time>-<pid>"); @state: what waits.
 * Return: 0, or -1 when the record could not be written (the folder then has no record and stays).
 *
 * What the user gets: the folder says which editor owns it and whether anything is left to review, so a
 * later editor neither removes the copies of a running one nor keeps the copies of a finished review.
 */
int wpe_ckf_mark(const char *leaf, WpeCkfState state);

/**
 * wpe_ckf_drop - Remove a checkpoint's folder and everything in it.
 * @leaf: the folder below the state folder.
 * Return: 0 when it is gone or was not there, -1 when something stayed.
 *
 * What the user gets: the copies of their files go with the review that is over.  A link at the folder's
 * name, or a folder that is not the user's own, is left alone.
 */
int wpe_ckf_drop(const char *leaf);

/**
 * wpe_ckf_sweep - At a start: remove the folders of editors that are gone and have nothing unreviewed.
 * @now: the time now.
 *
 * Settled folders go; an unreviewed one younger than WPE_CKF_KEEP_DAYS days is kept and remembered for
 * wpe_ckf_left_take, an older one goes.  A folder of an editor that runs, or whose record is missing,
 * unreadable or of another version, stays and is not named.  Silent.
 */
void wpe_ckf_sweep(time_t now);

/**
 * wpe_ckf_left_take - The next folder the sweep kept with unreviewed changes, once.
 * @path/@n: receive its full path; @more: receives how many more were kept and not named.
 * Return: 1 with a folder, 0 when nothing is left to say.
 *
 * What the user gets: the assistant's pane says once that an earlier editor left changes nobody reviewed,
 * and where its copies are.
 */
int wpe_ckf_left_take(char *path, size_t n, int *more);

#endif
