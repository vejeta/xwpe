/* we_ai_openrun.h -- the file that stands on disk while the assistant's run is open.

   A run changes the user's files, and what it changed is shown to him when it is over.  An editor that ends in
   the middle (a logout, a kill, a crash, the power) cannot show anything, so the checkpoint's folder
   (we_ai_ckfolder.h) holds a file from the moment the checkpoint is taken: what was in the workspace then
   (the record's lines, we_ai_ckrec.h) and, added behind it, what the run is known to have done.  The next
   editor makes the review from it.

   Whose change is a file?  Between the end and the next start the user may have worked in his files.  A file is
   the run's when its text is the one the run is known to have left there, by its digest; no date says it.
   Every other changed file is the user's until he says otherwise.

   The text: a first line with the version, the head, the record's lines, a line that ends them, and then one
   line for each thing learned later, of which the last one about a file counts.  A last line that is cut (the
   power went) is dropped; anything else that is not right makes the file unreadable, since somebody else may
   have written it.

   Plain C with the record, the lines and the format owner, so a unit test links it with nothing of the editor. */
#ifndef WE_AI_OPENRUN_H
#define WE_AI_OPENRUN_H

#include "we_ai_ckrec.h"
#include "we_ai_lines.h"
#include "we_runhash.h"
#include "we_seen.h"

/** The file's name inside a checkpoint's folder. */
#define WPE_OPENRUN_LEAF "open"

/** What is known of the text of one file. */
typedef struct {
 char *path;
 char  wrote[WPE_LINE_HEX];     /* what the run left there last, "" when that is not known */
 char  saved[WPE_LINE_HEX];     /* what the user saved there after it, "" for none */
 char  kept[WPE_LINE_HEX];      /* the text he said yes to in the review, "" for none */
} WpeOpenRunFile;

/** An open run. */
typedef struct {
 char           *root;          /* the workspace, its real name */
 char           *as;            /* the name it was opened by: the same, or a link's.  The reader's caller asks
                                   whether it still leads to @root before it believes a name below it */
 WpeSeen         folder;        /* its look at the checkpoint: is it still that folder? */
 char           *ref;           /* the checkpoint's commit; NULL for a checkpoint of copies */
 char           *alternate;     /* the repository's objects, with @ref */
 long            engine;        /* the pid of the hosted engine, 0 when none runs */
 char           *engine_start;  /* which process that is, as wpe_journal_program_put says it */
 int             quiet;         /* 0 while the run is at work; else WPE_OPENRUN_RESTS or WPE_OPENRUN_OVER */
 WpeOpenRunFile *file;
 int             n, cap;
 int            *slot;          /* the files by their names: a file's number plus 1, 0 for a free place */
 size_t          slots;
} WpeOpenRun;

/** What reading the file gave. */
typedef enum {
 WPE_OPENRUN_READ,
 WPE_OPENRUN_OTHER_VERSION,     /* another version of the editor wrote it */
 WPE_OPENRUN_OTHER_FOLDER,      /* it is of another workspace */
 WPE_OPENRUN_UNREADABLE         /* it is not whole, or somebody else wrote it */
} WpeOpenRunRead;

/** What a line behind the head says of a file. */
typedef enum {
 WPE_OPENRUN_WROTE = 'w',       /* the run left this text */
 WPE_OPENRUN_SAVED = 's',       /* the user saved this text while the run worked */
 WPE_OPENRUN_KEPT  = 'y'        /* the user said yes to this text in the review */
} WpeOpenRunSays;

/** The file as it is first written: the head and all the record knows.  Malloc'd, NULL out of memory. */
char *wpe_openrun_text(const WpeOpenRun *o, const WpeCkRecord *r);

/** The line that says @says of the text with the digest @sha at @path.  Malloc'd, NULL out of memory. */
char *wpe_openrun_line(WpeOpenRunSays says, const char *path, const char *sha);

/** The line that says a hosted engine started (@pid and its @start), or with @pid 0 that it ended. */
char *wpe_openrun_line_engine(long pid, const char *start);

/** Nothing of the run is at work, and the kept list beside the file tells all of it. */
#define WPE_OPENRUN_RESTS 1
/** The run is over: what is not in the list, nor in a folder the list has as closed, is nothing of the run. */
#define WPE_OPENRUN_OVER  2

/** The line that says so (@quiet one of the two), or with 0 that the run works again. */
char *wpe_openrun_line_quiet(int quiet);

/**
 * wpe_openrun_read - Read the file back.
 * @o: receives the run; free it with wpe_openrun_free, whatever this returns.
 * @text: the file; @root: the workspace the reader is in, its real name; @r: a new record begun for it, which receives what the
 * checkpoint knew.
 */
WpeOpenRunRead wpe_openrun_read(WpeOpenRun *o, const char *text, const char *root, WpeCkRecord *r);

/** Is the text with this digest the one the run left at @path, and no save of the user's came after it? */
int wpe_openrun_is_the_runs(const WpeOpenRun *o, const char *path, const char *sha);

/** Did the user say yes to this very text at @path? */
int wpe_openrun_is_kept(const WpeOpenRun *o, const char *path, const char *sha);

/**
 * wpe_openrun_same_folder - Is the workspace still the folder the run was in?
 * @o: the run; @now: the look at the folder now; @r: the record that was read with it.
 * Return: 1 when it is, else 0.
 *
 * A restart can give the same disk another number.  The folder is the same one when its inode agrees and its
 * birth time where the system gives one, never by its name; the looks of the record that were made on its old
 * number are then changed to the new one.
 */
int wpe_openrun_same_folder(WpeOpenRun *o, const WpeSeen *now, WpeCkRecord *r);

/**
 * wpe_openrun_steer_text - The digests of the attributes and config files that steer git, as text, malloc'd.
 * wpe_openrun_steer_read - They read back; 0, or -1 when the text is not whole (@h is then empty).
 *
 * What the user gets: the next editor's git reads his files with his filters and line ends, and not with ones the
 * run put there.  Every editor whose git is steered by a file the run changed reads the files without filters.
 */
char *wpe_openrun_steer_text(const WpeRunHashes *h);
int   wpe_openrun_steer_read(WpeRunHashes *h, const char *text);

void wpe_openrun_free(WpeOpenRun *o);

/* ---- when was it changed? ----
   The record and the review decide by what a file holds.  Where that cannot say who wrote it, this file says only
   whether it was changed after the run had stopped writing, to leave such a file to the user. */

/** A turn of a hosted engine begins (@over 0), or its result has come (1): the moment is kept. */
void wpe_openrun_turn_over(int over);

/**
 * wpe_openrun_after_turn - Was this name changed once the hosted engine's turn had ended?
 *
 * What the user gets: a file he edits in another program while the look after the turn is still to come is not
 * taken for the engine's.
 * Return: 1 when it was changed later, or nothing can say; 0 when not, or no turn has ended.
 */
int wpe_openrun_after_turn(const char *path);

/**
 * wpe_openrun_written_since - Was this name written, made or taken away in or after the second @since?
 *
 * What the user gets: a file he edited before the engine was told to end is not named among its last writes.  Of a
 * file that is gone, its folder says when; when nothing says, the file is taken for written.
 */
int wpe_openrun_written_since(const char *path, time_t since);

#endif /* WE_AI_OPENRUN_H */
