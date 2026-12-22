/* we_ai_ckfolder.h -- how long a checkpoint's folder below the state folder lives.

   The assistant's checkpoint keeps copies of the user's files in
   <state>/checkpoints/<time>-<pid>, so a review can put them back.  Each such
   folder carries a small record (a journal kind of its own, we_journal.h)
   that names the editor that made it (pid, start time, boot, host and pid
   namespace), the folder's own name, and whether something is still waiting
   for the user: changes not yet answered (the folder is "unreviewed") or
   nothing (it is "settled").

   The rule: the editor deletes only what the user has answered.  At the end of
   an editor the folder of a settled checkpoint is removed; one with changes
   nobody answered stays.  At a start, the folders of editors that are gone are
   looked at: a settled one is removed; an unreviewed one is never removed by a
   clock, it is counted and told to the user, who keeps or drops each.  A
   folder of an editor that still runs, or of one this machine cannot tell is
   gone (another host or pid namespace, another version of the record), is left
   as it is, and so is a folder whose name is not the one the editor gives or
   whose record names another folder.  Nothing is removed through a link.

   Plain C with the journal, the tree drop, the read and the places owners, so
   a unit test links it with those. */
#ifndef WE_AI_CKFOLDER_H
#define WE_AI_CKFOLDER_H

#include <stddef.h>
#include <time.h>

#include "we_path.h"

/** The folder below the state folder that holds the checkpoints' folders. */
#define WPE_CKF_SUB        "checkpoints"
/** The record's name inside a checkpoint's folder, and its journal kind and version. */
#define WPE_CKF_RECORD     "owner.rec"
#define WPE_CKF_KIND       "ckdir"
#define WPE_CKF_VERSION    "2"
#define WPE_CKF_SECONDS_PER_DAY 86400L
/** The most folders one pass of the user's list names; the rest are counted in the same line. */
#define WPE_CKF_LEFT_MAX   8

/** What waits for the user in a checkpoint's folder. */
typedef enum {
 WPE_CKF_UNREVIEWED,    /* changes the user has not answered, or nobody can tell */
 WPE_CKF_SETTLED        /* the review was answered or found nothing: the copies serve nothing more */
} WpeCkfState;

/** One folder with changes nobody answered. */
typedef struct {
 char      leaf[WPE_PATH_SIZE];    /* "checkpoints/<name>", for wpe_ckf_drop */
 char      path[WPE_PATH_SIZE];    /* the full path, to show */
 time_t    made;                   /* when the record was last written */
 long long bytes;                  /* what the copies take */
} WpeCkfRun;

/** What the start found, for the one line the pane says. */
typedef struct {
 int       count;                  /* folders with unanswered changes of editors that are gone */
 time_t    oldest;                 /* the oldest of them, 0 when none */
 long long bytes;                  /* what they take together */
} WpeCkfSummary;

/**
 * wpe_ckf_mark - Write the record of a checkpoint's folder, as this editor.
 * @leaf: the folder below the state folder ("checkpoints/<time>-<pid>"); @state: what waits.
 * Return: 0, or -1 when the record could not be written.
 *
 * What the user gets: the folder says which editor owns it and whether anything is left to answer.  The record
 * is replaced whole.  When "unreviewed" cannot be written (a full disk) the old record is taken away, so a
 * folder that has newer copies is never left saying "settled"; a folder with no record stays.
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
 * wpe_ckf_sweep - At a start: remove the folders of editors that are gone and have nothing unanswered.
 * @now: the time now.
 *
 * Settled folders go.  Unreviewed ones stay and are counted for wpe_ckf_summary_take, never removed by a
 * clock.  A folder this machine cannot tell is abandoned, or that is not the editor's own, stays and is not
 * named.  Silent.
 */
void wpe_ckf_sweep(time_t now);

/**
 * wpe_ckf_summary_take - What the start found, once.
 * @s: receives it.
 * Return: 1 with the summary when there were folders with unanswered changes, 0 when there are none or it was taken.
 *
 * What the user gets: the assistant's pane says once how many there are, how old the oldest is and how much space
 * they take.
 */
int wpe_ckf_summary_take(WpeCkfSummary *s);

/**
 * wpe_ckf_runs - The folders with unanswered changes of editors that are gone, now, oldest first.
 * @out/@max: receive up to @max of them.
 * Return: how many there are in all (more than @max when the list was cut).
 *
 * What the user gets: the list the user keeps or drops from, read again each time, so a folder that went or
 * came meanwhile is not shown wrongly.
 */
int wpe_ckf_runs(WpeCkfRun *out, int max);

#endif
