/* we_ai_ckfolder.h -- how long a checkpoint's folder below the state folder lives.

   The assistant's checkpoint keeps copies of the user's files in
   <state>/checkpoints/<time>-<pid>, so a review can put them back.  Each such
   folder carries a small record (a journal kind of its own, we_journal.h)
   that names the editor that made it (pid, start time and boot), the machine
   (its id, never its host name), the pid namespace, the folder's own name, and
   whether something is still waiting for the user: changes not yet answered
   (the folder is "unreviewed") or nothing (it is "settled").  A list of the
   user's files whose copies it holds (`index`) lets the user see what a drop
   would remove.

   The rule: the editor deletes only what the user has answered.  At the end of
   an editor the folder of a settled checkpoint is removed; one with changes
   nobody answered stays.  At a start, the folders of editors that are gone are
   looked at: a settled one is removed; an unreviewed one is never removed by a
   clock, it is counted and told to the user, who keeps or drops each.  An
   owner is gone only when this machine can know it: the same machine and
   another boot is gone for sure; the same machine and boot, with the pid
   namespace the same and the process not running, is gone; another machine,
   or one that cannot be told, is not known.  What cannot be judged (another
   machine, no record, another version, a name the editor does not give, a
   record that names another folder) is left as it is and told apart, and never
   dropped by the editor.  Nothing is removed through a link.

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
#define WPE_CKF_VERSION    "3"
/** The list of the user's files whose copies a checkpoint's folder holds, one path to a line. */
#define WPE_CKF_INDEX      "index"
#define WPE_CKF_SECONDS_PER_DAY 86400L
/** The most folders one pass of the user's list asks about; the rest are counted. */
#define WPE_CKF_LEFT_MAX   8
/** The files a question names, and the room of one name. */
#define WPE_CKF_FILES_SHOWN 3
#define WPE_CKF_NAME_ROOM   WPE_PATH_SIZE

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
 int       unsure;                 /* this machine has no id: nobody can tell if its editor still runs */
 int       nfiles;                 /* how many of the user's files the copies are of (0 when the index is missing) */
 char      files[WPE_CKF_FILES_SHOWN][WPE_CKF_NAME_ROOM];   /* the first of them */
} WpeCkfRun;

/** What the start found, for the one line the pane says. */
typedef struct {
 int       count;                  /* folders with unanswered changes of editors that are gone */
 time_t    oldest;                 /* the oldest of them, 0 when none */
 long long bytes;                  /* what they take together */
 int       no_id;                  /* this machine gives no id: the folders below are "earlier runs", not "another machine" */
 int       unjudged;               /* folders this machine cannot judge (another machine, no record, no id here) */
 char      unjudged_first[WPE_PATH_SIZE];   /* the first of them */
} WpeCkfSummary;

/**
 * wpe_ckf_mark - Write the record of a checkpoint's folder, as this editor.
 * @leaf: the folder below the state folder ("checkpoints/<time>-<pid>"); @state: what waits.
 * Return: 0, or -1 when the record could not be written (also when this machine has no id).
 *
 * What the user gets: the folder says which editor owns it and whether anything is left to answer.  The record
 * is replaced whole.  When "unreviewed" cannot be written (a full disk) the old record is taken away, so a
 * folder that has newer copies is never left saying "settled"; a folder with no record stays.
 */
int wpe_ckf_mark(const char *leaf, WpeCkfState state);

/** What a claim of a folder found. */
typedef enum {
 WPE_CKF_CLAIMED,       /* its record names this editor now */
 WPE_CKF_HELD,          /* another editor has it, or takes it at this moment */
 WPE_CKF_NOT_WRITTEN    /* the record could not be written (a full disk): it stands as it was, for a later try */
} WpeCkfClaim;

/**
 * wpe_ckf_claim - Take the folder of an editor that is gone, with the review that waits in it.
 * @leaf: the folder below the state folder.
 *
 * What the user gets: of two editors he starts at the same moment in one workspace, one offers the review and
 * the other says nothing of it.  The folder is locked while its record is judged once more and written anew;
 * the system drops the lock with the process, so an editor that is killed in between leaves nothing locked.
 */
WpeCkfClaim wpe_ckf_claim(const char *leaf);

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
 * wpe_ckf_drop_asked - Remove a folder the user said to drop, unless its editor is running now.
 * @leaf: the folder below the state folder; @in_use: receives 1 when it was kept because its editor runs.
 * Return: 0 when it is gone, -1 when it stayed (in use, or something stayed).
 *
 * What the user gets: an editor that started or was resumed since the question is never robbed of the copies
 * its review needs: the drop judges again, just before it deletes, and what is alive is kept.
 */
int wpe_ckf_drop_asked(const char *leaf, int *in_use);

/**
 * wpe_ckf_sweep - At a start: remove the folders of editors that are gone and have nothing unanswered.
 * @now: the time now.
 *
 * Settled folders go.  Unreviewed ones stay and are counted for wpe_ckf_summary_take, never removed by a
 * clock.  A folder this machine cannot judge stays and is counted apart.  Silent.
 */
void wpe_ckf_sweep(time_t now);

/**
 * wpe_ckf_summary_take - What the start found, once.
 * @s: receives it.
 * Return: 1 with the summary when there were folders to tell of, 0 when there are none or it was taken.
 *
 * What the user gets: the assistant's pane says once how many there are, how old the oldest is, how much space
 * they take, and how many it cannot judge, with the first one's place.
 */
int wpe_ckf_summary_take(WpeCkfSummary *s);

/**
 * wpe_ckf_runs - The folders to ask the user about, now, oldest first: unanswered changes of editors that are
 * gone, and, on a machine with no id, every whole record (its editor cannot be told to still run).
 * @out/@max: receive up to @max of them.
 * Return: how many there are in all (more than @max when the list was cut).
 *
 * What the user gets: the list the user keeps or drops from, read again each time, with the first of the
 * files each would remove.
 */
int wpe_ckf_runs(WpeCkfRun *out, int max);

/**
 * wpe_ckf_unjudged - The folders this machine cannot judge, now.
 * @out/@max: receive up to @max paths.
 * Return: how many there are in all.
 *
 * What the user gets: folders the editor will not touch are named, so they can be looked at by hand.
 */
int wpe_ckf_unjudged(char (*out)[WPE_PATH_SIZE], int max);

#endif
