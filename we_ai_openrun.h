/* we_ai_openrun.h -- the file that stands on disk while the assistant's run is open.

   A run changes the user's files, and what it changed is shown to him when it is over.  An editor that ends in
   the middle (a logout, a kill, a crash, the power) cannot show anything, so the checkpoint's folder
   (we_ai_ckfolder.h) holds a file from the moment the checkpoint is taken: what was in the workspace then
   (the record's lines, we_ai_ckrec.h) and, added behind it, what the run is known to have done.  The next
   editor makes the review from it.

   Whose change is a file?  Between the end and the next start the user may have worked in his files.  A file is
   the run's when its text is the one the run is known to have left there, by its digest.  Where no digest is
   known, it is the run's when its change time (which no program can set) lies in a time in which a command or a
   tool of the run was at work: from the beginning to the last line written of that time, and not before it, not
   between two and not after.  The folders between it and the workspace's top must not have changed after the last
   of those lines; the top is not asked.  A file that is gone is dated by the folder that holds what is left of its
   name.  No date counts after another boot, when the clock was set meanwhile, on another disk than the
   workspace's, or on a file system whose times are not this machine's.  A save of the user's in the editor counts
   before any date.  Every other changed file is the user's until he says otherwise.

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
 int   saving;                  /* his Save of it began, and nothing says what became of it */
} WpeOpenRunFile;

/** A time in which a command or a tool of the run was at work: its first line and the last one written. */
typedef struct {
 WpeSeenMoment from, to;
} WpeOpenRunSpan;

/** The most bytes of the name of a boot, with its NUL. */
#define WPE_OPENRUN_BOOT_MAX 64

/** The clock as one line about the run's work holds it. */
typedef struct {
 WpeSeenMoment at;                          /* as the files are stamped */
 long long     off_ms;                      /* that clock less the time since the boot: it moves when the clock is set */
 char          boot[WPE_OPENRUN_BOOT_MAX];  /* which boot, "" when nobody can tell */
} WpeOpenRunClock;

/** What a line about the run's work says. */
typedef enum {
 WPE_OPENRUN_BEGINS = 'b',      /* a command or tool begins, with none at work before it */
 WPE_OPENRUN_WORKS  = 'a',      /* one is still at work */
 WPE_OPENRUN_ENDS   = 'e'       /* the last one is over */
} WpeOpenRunWork;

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
 WpeOpenRunSpan *span;          /* the times of work, in their order */
 int             spans, span_cap;
 int             at_work;       /* the last one has no end line yet */
 int             undated;       /* the lines tell of two boots, of none, or of a clock that was set: no date counts */
 int             living;        /* these are the times of the editor that reads them: no boot lies between two lines,
                                   also where the system names none */
 long long       off_ms;        /* the clock and the boot of the first of those lines */
 char            boot[WPE_OPENRUN_BOOT_MAX];
 int             has_over;      /* a keeper outlived the editor and saw the end of its command (we_ai_gone.h), at: */
 WpeSeenMoment   over;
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

/** The line that says that the user's own Save is about to write @path: a kill before the line about the text he saved
    leaves the file a doubt, whatever its date.  Malloc'd, NULL out of memory. */
char *wpe_openrun_line_saving(const char *path);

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

/**
 * wpe_openrun_gone_take - Take what the keepers of the run's commands said when the editor had gone (we_ai_gone.h).
 * @o: the run, read; @text: their file; @run: the name of the checkpoint's folder, which that file must name.
 *
 * What the user gets: what a command wrote between the editor's last line and its end is the run's too.  The time of
 * work goes on to the end of the editor, not of the command: a change between the two can be his.  An editor that
 * had said nothing for longer than one that answers ever does had hung, and then what changed meanwhile can be his.
 */
void wpe_openrun_gone_take(WpeOpenRun *o, const char *text, const char *run);

/**
 * wpe_openrun_gone_alone - Take the end of the command from the keepers of a run that has no time of work.
 * @o, @text, @run: as above; @now: the clock now, with this boot, which the lines must be of.
 *
 * What the user gets: a hosted engine that told of no tool leaves no time of work, and no change is dated against
 * such a run.  Its keeper saw it end all the same, so what he makes in git's folders after a kill is known as his.
 */
void wpe_openrun_gone_alone(WpeOpenRun *o, const char *text, const char *run, const WpeOpenRunClock *now);

/** Did the user save this file in the editor while the run worked, or begin to, with nothing of the run's known since? */
int wpe_openrun_he_saved(const WpeOpenRun *o, const char *path);

/** The clock now, for a line that says @work; the caller names the boot in @c->boot.  A beginning is read as the
    files are stamped, which may lag; an end by the fine clock, which no stamp made before it is ahead of. */
void wpe_openrun_clock(WpeOpenRunClock *c, WpeOpenRunWork work);

/** The line that says @work at the clock @c.  Malloc'd, NULL out of memory. */
char *wpe_openrun_line_work(WpeOpenRunWork work, const WpeOpenRunClock *c);

/** Take that saying into @o's times of work: what reading such a line does, also for the editor at work, which
    holds the times of its own run in a zeroed WpeOpenRun.  Return: 0, or -1 out of memory. */
int wpe_openrun_work_note(WpeOpenRun *o, WpeOpenRunWork work, const WpeOpenRunClock *c);

/**
 * wpe_openrun_dates_count - May a change be dated against this run's times of work?
 * @o: the run; @top: the workspace, or the one file that is asked about; @now: the clock now, with this boot.
 * Return: 1 in the boot of those lines, with the clock as it was, on a file system whose change times are this
 * machine's; else 0.
 */
int wpe_openrun_dates_count(const WpeOpenRun *o, const char *top, const WpeOpenRunClock *now);

/**
 * wpe_openrun_dated - Was what is at @path, or is gone from there, changed while the run was at work?
 * @o: a run whose dates count; @top: the workspace's real name; @path: a name below it.
 *
 * What the user gets: r gives back what a command changed also when the editor was killed before anyone looked,
 * and leaves what he changed before a command, between two or after the last.
 * Return: 1 when the dates show it, else 0.
 */
int wpe_openrun_dated(const WpeOpenRun *o, const char *top, const char *path);

/**
 * wpe_openrun_way_is_folders - Is each name between @top and @path a folder itself, no link and no file?
 *
 * What the user gets: a file whose folder a command moved aside, with a link put at its name, is not judged by what
 * the link leads to.  Return: 1 when so, also for a name that is not below @top, else 0.
 */
int wpe_openrun_way_is_folders(const char *top, const char *path);

/**
 * wpe_openrun_changed_outside - Do the times of work show that the object of @s was last changed outside them all?
 * @o: a run whose dates count; @s: the look at the file.
 *
 * What the user gets: in the editor that saw the run, r takes back all the assistant did, also what a command moved
 * or copied with an old time, and leaves what has a change time of no command.  Only the object is asked, not the
 * folders above it, and without a look nothing is shown.  This is the other verdict on the same times: a next editor
 * saw nothing of the run and asks wpe_openrun_dated.
 * Return: 1 when the change time lies in no time of work, else 0.
 */
int wpe_openrun_changed_outside(const WpeOpenRun *o, const WpeSeen *s);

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
 * A list made in a project too large to be looked at whole says so (@h->cut).
 */
char *wpe_openrun_steer_text(const WpeRunHashes *h);
int   wpe_openrun_steer_read(WpeRunHashes *h, const char *text);

void wpe_openrun_free(WpeOpenRun *o);

/**
 * wpe_openrun_written_since - Was this name written, made or taken away in or after the second @since?
 *
 * What the user gets: a file he edited before the engine was told to end is not named among its last writes.  Of a
 * file that is gone, its folder says when; when nothing says, the file is taken for written.
 */
int wpe_openrun_written_since(const char *path, time_t since);

#endif /* WE_AI_OPENRUN_H */
