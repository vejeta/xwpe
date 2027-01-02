/* we_ai_ckrec.h -- what the assistant's checkpoint knows about each path.

   A checkpoint is taken before a run and read again when the run is over.
   Both moments are kept here, in one record, and the record is the only code
   that says a path was created, removed, moved, replaced, stayed, or that
   nobody can say.  A name that is missing from a list has four possible
   causes (it was not there, the walk was refused, the walk was cut, or the
   object is there under another name); every cause is kept, so a refusal or a
   bound after the run is on record like one before it, and "the review saw
   everything" is said only when nothing was left unseen.

   A name is judged by the object behind it (we_seen.h), never by its spelling
   alone: an object the checkpoint saw is not called new under another name.

   Plain C: libc, we_read.h, we_seen.h and we_path.h only, no curses and no
   editor type, so a unit test links it alone, as it does we_read.c. */
#ifndef WE_AI_CKREC_H
#define WE_AI_CKREC_H

#include <stddef.h>
#include <sys/types.h>

#include "we_path.h"
#include "we_read.h"
#include "we_seen.h"

#ifdef __GNUC__
#define WPE_CK_RESULT __attribute__((warn_unused_result))
#else
#define WPE_CK_RESULT
#endif

/** The most files a walk lists on one side.  On the "then" side every file
    counts; on the "now" side only a name the checkpoint did not know counts,
    so the files a run makes are found in a workspace that already held the
    bound. */
#define WPE_CK_WALK_MAX 2000
/** The room the row text of a verdict needs: Messages is 38 columns wide in
    the default layout and a row also carries a path and a line number. */
#define WPE_CK_ROW_MAX 28
/** How many notes a review says in the pane; the others are in the trace. */
#define WPE_CK_NOTES_SHOWN 6
/** The room for one sentence of the owner. */
#define WPE_CK_SENTENCE_MAX 1800
/** The image number of a verdict that has no before image. */
#define WPE_CK_NO_IMAGE (-1)
/** The room for a text's digest: 64 hexadecimal digits and the end (the size of WPE_RUNHASH_HEX). */
#define WPE_CK_TEXT_HEX 65

typedef struct WpeCkRecord WpeCkRecord;

/** The two moments: the checkpoint, and the review or the revert. */
typedef enum { WPE_CK_THEN, WPE_CK_NOW } WpeCkSide;

/** Why a place was not reached.  WPE_CK_WHY_NONE is "it was reached". */
typedef enum {
 WPE_CK_WHY_NONE,
 WPE_CK_WHY_REFUSED,        /* the folder or the file could not be opened */
 WPE_CK_WHY_BOUND,          /* the walk stopped at its bound */
 WPE_CK_WHY_NOT_LISTED,     /* a place the walk does not read by design */
 WPE_CK_WHY_ROOT_REPLACED,  /* the workspace folder is not the one held */
 WPE_CK_WHY_TOOL,           /* git could not give its list */
 WPE_CK_WHY_IMAGE_LOST,     /* the before image cannot be read back */
 WPE_CK_WHY_LATE_COPY,      /* THEN note: the checkpoint did not look at the path, its copy is
                               from before the assistant's first write to it */
 WPE_CK_WHY_SANDBOX,        /* the sandbox that holds git could not be started, so git was not read */
 WPE_CK_WHY_STOPPED,        /* the user stopped the review's round before git listed it */
 WPE_CK_WHY_BITS            /* the permission bits of the files git tracks were not all looked at */
} WpeCkWhy;

/** What the checkpoint or the review says about one path. */
typedef enum {
 WPE_CK_STAYED,            /* there then, there now; an edit is the caller's diff */
 WPE_CK_CREATED,           /* proven: the run made this object under this name */
 WPE_CK_REMOVED,           /* held then, absent now: r puts it back */
 WPE_CK_REMOVED_NO_COPY,   /* listed then, absent now: said, not put back */
 WPE_CK_MOVED,             /* an object the checkpoint saw, under another name now */
 WPE_CK_MOVED_HIDDEN,      /* the path is where it was; the object is under a hidden name now (from) */
 WPE_CK_LINKED,            /* an object the checkpoint saw, and its old name still holds it */
 WPE_CK_MAYBE_COPY,        /* new object as large as a name the run removed with no copy, or
                              an object that is new or that name's, changed: number_came_back */
 WPE_CK_REPLACED,          /* listed then, another object under the name now */
 WPE_CK_CHANGED_NO_COPY,   /* listed then, the same object now, written since; no copy to put back */
 WPE_CK_NOT_READABLE_NOW,  /* held then, refused now: r puts the image back */
 WPE_CK_CANNOT_SAY,        /* why says which place was not reached */
 WPE_CK_CHANGED_SINCE,     /* a review kept from an earlier start: not as the run left it, so r leaves it
                              (the record never gives it, only the caller that reads the kept list) */
 WPE_CK_DOUBT,             /* the editor ended in the middle of the run: changed or new, by the run or by the
                              user, nobody can say.  r leaves it, f asks (from the kept list, as above) */
 WPE_CK_MISSING,           /* the same for a file that is gone */
 WPE_CK_BITS,              /* its permission bits are others: r puts them back.  A row beside the file's other rows,
                              or alone (from the review's look at the bits, never from the record's judge) */
 WPE_CK_BITS_DOUBT,        /* the same after an editor that ended in the middle: r leaves them, f asks */
 WPE_CK_SAVED_BY_YOU       /* his own Save over a change of the run: r leaves it (the caller that knows of the
                              save gives it, the record's judge never) */
} WpeCkVerdictKind;

/** How a removed file's folder stands now: what r can do for it. */
typedef enum {
 WPE_CK_FOLDER_THERE,      /* the folder is there */
 WPE_CK_FOLDER_GONE,       /* the folder is not there */
 WPE_CK_FOLDER_IS_A_FILE   /* something that is not a folder is in its place */
} WpeCkFolderNow;

/** The verdict on one path. */
typedef struct {
 WpeCkVerdictKind kind;
 WpeCkWhy         why;          /* CANNOT_SAY and NOT_READABLE_NOW */
 const char      *path;         /* the name now (the name then, for a removal) */
 const char      *from;         /* MOVED, LINKED, MAYBE_COPY: the name then, else NULL */
 int              image;        /* the before image's number, or WPE_CK_NO_IMAGE */
 int              is_folder;    /* the verdict is about a folder */
 int              under_folder; /* MOVED: its folder moved too, and that verdict acts for it */
 WpeCkVerdictKind object;       /* REPLACED: what the object now at the name is (CREATED,
                                   MOVED, LINKED, MAYBE_COPY or CANNOT_SAY) */
 int              number_came_back; /* MAYBE_COPY: it has the number of from and other bytes, and no birth
                                   time proves whether it is that file changed or a new one */
 WpeCkFolderNow   folder_now;   /* REMOVED: where its folder stands */
 WpeReadOutcome   read;         /* the read owner's refusal, for the reason */
 int              was_link;     /* STAYED or REMOVED: a link was at the name, and wpe_ckrec_link_then says where it led */
} WpeCkVerdict;

/** One place that was not reached, with the sentence that says so. */
typedef struct {
 WpeCkSide side;
 WpeCkWhy  why;
 char     *where;                    /* the folder or file, or the workspace */
 char      reason[WPE_PATH_MSG_MAX]; /* the read owner's words, or the tool's */
 int       count;                    /* BOUND: how many files the walk listed */
} WpeCkNote;

/** What the walk needs from its caller: nothing else reaches the editor. */
typedef struct {
 int         bound;         /* files per side before a walk stops; 0 is WPE_CK_WALK_MAX */
 void      (*trace)(const char *line);  /* a line for the run's trace, or NULL */
 /* A test seam: called before the walk enters the subfolders of a folder,
    so a test can swap one for a link at that moment.  The editor passes the
    hook that does nothing unless the test names it. */
 void      (*before_enter)(void);
} WpeCkAsk;

WpeCkRecord *wpe_ckrec_new(const WpeCkAsk *ask);
/* The workspace folder the caller holds open and checks itself; every other
   watched root is checked after the run. */
void         wpe_ckrec_hold_root(WpeCkRecord *r, const char *root);
/* A record made at a later start speaks of a run that began before it: @then is a look at something that was made when
   that run's checkpoint was taken.  Without its birth no file counts as older than the run, until wpe_ckrec_began_by
   gives the moment the run's first command or tool began: it is taken only when no better one is known. */
void         wpe_ckrec_began_with(WpeCkRecord *r, const WpeSeen *then);
void         wpe_ckrec_began_by(WpeCkRecord *r, const WpeSeenMoment *work);
void         wpe_ckrec_free(WpeCkRecord *r);

/* Fill one side: every watched folder is given to the walk. */
void wpe_ckrec_walk(WpeCkRecord *r, WpeCkSide side, const char *folder);
/* A folder the caller found silent: a place nobody read, and no later look goes into it. */
void wpe_ckrec_silent_folder(WpeCkRecord *r, WpeCkSide side, const char *folder);

/** A text by its SHA-256.  @known 0: nobody could read it.  The record never reads a file: the
    caller hashes the bytes it holds and hands the digest over. */
typedef struct {
 int  known;
 char hex[WPE_CK_TEXT_HEX];
} WpeCkText;

/* The checkpoint's before image of a file, read whole.  @text is the digest of the image's bytes,
   or NULL when the caller has none (the text is then not known, and a comparison keeps a copy). */
void wpe_ckrec_then_image(WpeCkRecord *r, const char *path, int image, const WpeSeen *seen,
                          const WpeCkText *text);

/** What the checkpoint knows of one path, for a write that is about to happen. */
typedef enum {
 WPE_CK_THEN_HELD,     /* an image is kept */
 WPE_CK_THEN_LISTED,   /* looked at, no image; *seen is that look */
 WPE_CK_THEN_ABSENT,   /* the checkpoint read the folder to its end (or asked) and it was not
                          there; with git's lists: or git tracks it */
 WPE_CK_THEN_UNREAD    /* nobody looked: *why says why (refused, bound, not listed by design) */
} WpeCkThen;
/* What the checkpoint knows of @path.  @now is the look of the file at the path as it is now, or
   NULL when it is not known: with no entry for the path, the checkpoint's objects are searched for
   that identity first (a file the run moved and then writes is the object the checkpoint saw), then
   the folders the checkpoint read decide.  What the review saw decides no answer. */
WPE_CK_RESULT WpeCkThen wpe_ckrec_then_of(WpeCkRecord *r, const char *path, const WpeSeen *now,
                                          WpeSeen *seen, WpeCkWhy *why);
/* The editor knew of a write to this path.  @at_write is the look taken just before it; NULL when
   the editor was told after the write; a look that is not known (wpe_seen_known is 0) when the
   name was not there at that moment.  The first declaration of a path is the one kept. */
void wpe_ckrec_declare(WpeCkRecord *r, const char *path, const WpeSeen *at_write);
/* Has a write to this path been declared already?  The pane says a write has no copy once per file. */
int  wpe_ckrec_declared(WpeCkRecord *r, const char *path);
/* An image taken at the first write of a path the checkpoint never looked at.  @why is the cause
   of that, for the note the review says. */
void wpe_ckrec_then_image_late(WpeCkRecord *r, const char *path, int image, const WpeSeen *seen,
                               const WpeCkText *text, WpeCkWhy why);

/** Where the text a write is about to replace is held. */
typedef enum {
 WPE_CK_OLD_NOTHING,     /* no file at the name: nothing is replaced */
 WPE_CK_OLD_HELD,        /* the checkpoint holds this very text: r puts it back */
 WPE_CK_OLD_OWN,         /* it is what the run's own last write left */
 WPE_CK_OLD_EDITED,      /* the checkpoint holds an older text; this one is in no copy */
 WPE_CK_OLD_MADE,        /* not there at the checkpoint, and not the run's write */
 WPE_CK_OLD_NO_COPY,     /* the checkpoint has no copy of the file (too large, unreadable, refused) */
 WPE_CK_OLD_NOT_CHECKED, /* the tool that holds the copy did not answer */
 WPE_CK_OLD_ASK_TOOL,    /* a tool's list covers the folder: its text must be asked first */
 WPE_CK_OLD_UNSURE       /* in no copy, and whose it is cannot be told: see wpe_ckrec_may_have_written */
} WpeCkOld;

/** Who holds the text the checkpoint can put back: an image the editor kept, or a tool (git). */
typedef enum { WPE_CK_FROM_IMAGE, WPE_CK_FROM_TOOL } WpeCkSource;

/* The text the tool (git) holds for a path, in the form `r` writes back.  Asked once per path. */
void wpe_ckrec_then_text(WpeCkRecord *r, const char *path, const WpeCkText *t);
/* The tool was asked and gave no text: @why WPE_CK_WHY_NONE is "its commit has no such file", any
   other cause is "it did not answer". */
void wpe_ckrec_then_no_text(WpeCkRecord *r, const char *path, WpeCkWhy why, const char *reason);
/* The tool's text of this path is over what the editor copies, so `r` cannot put it back either:
   every later question about the path is NO_COPY, and the tool is not asked again. */
void wpe_ckrec_then_too_large(WpeCkRecord *r, const char *path);
/* The words the tool gave when it did not answer for this path ("" when none): a later write
   served from the record says the same cause as the first. */
const char *wpe_ckrec_old_reason(WpeCkRecord *r, const char *path);
/* The run's own write left this text at the path (the bytes the editor wrote, or for the hosted
   engine the file as it was when the engine's result came back).  @after not known: forget it. */
void wpe_ckrec_wrote(WpeCkRecord *r, const char *path, const WpeCkText *after);
/* The writer may have left @text at the path, and that is not known: the file held it when the
   writer's write was noted, though it is not the text sent, or the writer was let write it and the
   write is not noted yet.  A later write over @text keeps it as UNSURE.  Forgotten by the next
   wpe_ckrec_wrote of the path. */
void wpe_ckrec_may_have_written(WpeCkRecord *r, const char *path, const WpeCkText *text);
/* Is this digest that of the text the run's own last write left at the path?  Then the text is in the run's record. */
int  wpe_ckrec_is_wrote(WpeCkRecord *r, const char *path, const char *hex);
/* THE question: where is the text that a write to @path is about to replace?  @look is the look of
   the file as it is now (as for wpe_ckrec_then_of: a file the run moved is found by its object,
   and a look that is not known says no file is there), @now the digest of its bytes (not known:
   they could not be read), @from receives who holds the text the checkpoint can put back (NULL
   when the caller does not need it).  Decided by content, never by time. */
WPE_CK_RESULT WpeCkOld wpe_ckrec_old_text(WpeCkRecord *r, const char *path, const WpeSeen *look,
                                          const WpeCkText *now, WpeCkSource *from);

/* The copies kept beside files, because nothing else holds their text.  @bak is the copy,
   @of_path the file it is the old text of, @why/@from what the question answered, @reason the
   words of NOT_CHECKED (NULL otherwise).  A copy listed twice is one entry, the newer answer. */
void wpe_ckrec_kept(WpeCkRecord *r, const char *bak, const char *of_path, WpeCkOld why,
                    WpeCkSource from, const char *reason);
/* The user's own Save wrote @path during the run; @after is the look taken just after it.  The review
   does not list the file while it is still what that save left (a later write lists it again). */
void wpe_ckrec_user_saved(WpeCkRecord *r, const char *path, const WpeSeen *after);
WPE_CK_RESULT int wpe_ckrec_user_saved_is(WpeCkRecord *r, const char *path, const WpeSeen *now);
/* The digest of the text that save left ("" when nobody could read it), said after wpe_ckrec_user_saved. */
void wpe_ckrec_user_saved_text(WpeCkRecord *r, const char *path, const char *hex);
/* The file was touched since that save: are its bytes to be read, because they may still be what he saved?  Then
   _still answers from their digest, with @now the look taken before they were read. */
WPE_CK_RESULT int wpe_ckrec_user_saved_asks_text(WpeCkRecord *r, const char *path, const WpeSeen *now);
WPE_CK_RESULT int wpe_ckrec_user_saved_still(WpeCkRecord *r, const char *path, const WpeSeen *now,
                                             const WpeCkText *text);
/* One of his saves of @path wrote over a file that was not as the checkpoint holds it: the review lists it as
   saved by him.  Said after wpe_ckrec_user_saved; it stays for the rest of the run. */
void wpe_ckrec_saved_over(WpeCkRecord *r, const char *path);
WPE_CK_RESULT int wpe_ckrec_saved_over_is(WpeCkRecord *r, const char *path);
/* Is this name a copy that a write of this run kept?  The review and the revert skip it. */
WPE_CK_RESULT int wpe_ckrec_kept_is(WpeCkRecord *r, const char *name);
/* The file a kept copy is the old text of, or NULL when @bak is not a kept copy. */
WPE_CK_RESULT const char *wpe_ckrec_kept_file(WpeCkRecord *r, const char *bak);
/* The names git ignores that existed at the checkpoint, are the same object and were written, or
   are another object now, and have no row (the array is the caller's, the names the record's).
   Returns how many, -1 when memory ran out.  The editor's own names are never among them. */
int wpe_ckrec_quiet_changed(WpeCkRecord *r, const char ***names);
/* A name the checkpoint asked for and did not read: absent, or refused. */
void wpe_ckrec_then_asked(WpeCkRecord *r, const char *path, const WpeReadOutcome *o);

/* A tool's list (git's): each name is looked at, a folder the tool listed to
   the end is complete, a folder it ignored is a place nobody read. */
void wpe_ckrec_tool_begin(WpeCkRecord *r, WpeCkSide side, const char *folder);
void wpe_ckrec_listed(WpeCkRecord *r, WpeCkSide side, const char *path);
/* The same, for a file git ignores: it is present and known, and never a row. */
void wpe_ckrec_listed_ignored(WpeCkRecord *r, WpeCkSide side, const char *path);
void wpe_ckrec_complete(WpeCkRecord *r, WpeCkSide side, const char *folder);
void wpe_ckrec_unread(WpeCkRecord *r, WpeCkSide side, const char *folder);

/* The checkpoint starts again (a try that failed leaves nothing behind). */
void wpe_ckrec_then_begin(WpeCkRecord *r);
/* The review starts again: forget what the last "now" saw. */
void wpe_ckrec_now_begin(WpeCkRecord *r);
/* A place the "now" side could not reach, and why. */
void wpe_ckrec_unreached(WpeCkRecord *r, WpeCkSide side, WpeCkWhy why, const char *where,
                         const WpeReadOutcome *o);
/* The places the checkpoint of @from could not reach are places of @to's checkpoint too. */
void wpe_ckrec_take_unreached(WpeCkRecord *to, const WpeCkRecord *from);
/* How many files one side had listed when it stopped at its limit, 0 when it listed all; and the same said again in the
   record of a review that was kept. */
int wpe_ckrec_stopped(const WpeCkRecord *r, WpeCkSide side);
void wpe_ckrec_stopped_then(WpeCkRecord *r, WpeCkSide side, const char *root, int count);
/* A before image that cannot be read back. */
void wpe_ckrec_image_lost(WpeCkRecord *r, const char *path, const WpeReadOutcome *o);

/* A held file as it is now.  Returns its bytes; on NULL the verdict says
   removed or not readable. */
WPE_CK_RESULT char *wpe_ckrec_now_text(WpeCkRecord *r, int image, size_t *len, WpeCkVerdict *v);

/* Judge every path.  The verdicts are the record's own, sorted by path, and
   stay valid until the next fill.  Returns how many. */
WPE_CK_RESULT int wpe_ckrec_judge_all(WpeCkRecord *r, const WpeCkVerdict **v);
/* The verdict of one path, from the last judge.  Returns 1 when there is one. */
WPE_CK_RESULT int wpe_ckrec_verdict_of(WpeCkRecord *r, const char *path, WpeCkVerdict *v);
/* May a revert take this name away?  Only for a CREATED file, judged now and
   still the object the review judged. */
WPE_CK_RESULT int wpe_ckrec_may_remove(WpeCkRecord *r, const char *path, WpeCkVerdict *v);
/* The checkpoint saw this folder with these permission bits (kept apart from the entries: no folder is
   "gone" by it, and one a tool's list could not name was there by it). */
void wpe_ckrec_folder_bits(WpeCkRecord *r, const char *path, mode_t bits);
/* Each plain file the record saw then and sees now under one name, with other permission bits: @say is told both.
   Only what the two looks say; the rows about its text are the judge's. */
typedef void (*WpeCkBitsSay)(const char *path, mode_t was, mode_t now, void *data);
void wpe_ckrec_bits_changed(WpeCkRecord *r, WpeCkBitsSay say, void *data);
/* The permission bits the checkpoint saw on a name, 1 when it knew them. */
WPE_CK_RESULT int wpe_ckrec_then_mode(WpeCkRecord *r, const char *path, mode_t *mode);
/* Did the checkpoint see a folder (wpe_ckrec_folder_bits) at this name, or at another spelling the disk takes for it? */
WPE_CK_RESULT int wpe_ckrec_folder_then(WpeCkRecord *r, const char *path);
/* A disk can take two spellings for one name (macOS), and git's spelling of a file need not be the disk's.  The
   checkpoint's walk met this name; a folder's bits say it too.  Kept only on such a disk. */
void wpe_ckrec_on_disk(WpeCkRecord *r, const char *path);
/* The path as the disk spelled each part of it at the checkpoint, as far as its walk met the parts: 1, or 0 when it met
   none, and on a disk that tells spellings apart. */
WPE_CK_RESULT int wpe_ckrec_disk_spelling(WpeCkRecord *r, const char *path, char *out, size_t sz);
/* Does the workspace's disk take two spellings for one name, as the checkpoint found it? */
WPE_CK_RESULT int wpe_ckrec_one_names(const WpeCkRecord *r);
/* After the run: git tracks this name.  Kept only on such a disk, until the next look begins. */
void wpe_ckrec_tracked(WpeCkRecord *r, const char *path);
/* Is this name, which git calls untracked, another spelling of a file git tracks (wpe_ckrec_tracked)?  Git says so when
   its settings are those of another system (core.ignorecase).  Not for a name the checkpoint had as untracked. */
WPE_CK_RESULT int wpe_ckrec_tracked_otherwise(WpeCkRecord *r, const char *path);
/* The same, the fresh look made at @leaf in the open folder @dirfd. */
WPE_CK_RESULT int wpe_ckrec_may_remove_at(WpeCkRecord *r, const char *path, int dirfd, const char *leaf,
                                          WpeCkVerdict *v);
/* A revert took one name of a file away: @before is the look it was judged by just then, @held is 1 when it moved
   the file elsewhere instead of unlinking it.  What the user gets: r takes every name the run gave one file, also
   where only the change time tells files apart and the first removal has moved it.  Another name is told anew only
   when it was, until then, the look that was judged, and differs now in nothing but that removal. */
void wpe_ckrec_name_taken(WpeCkRecord *r, const WpeSeen *before, int held);
/* Was the file of this look made before the run began?  No where the system tells no birth time. */
int wpe_ckrec_is_older_than_run(const WpeCkRecord *r, const WpeSeen *look);
/* Is its birth, or the date of its text, from before the run?  Neither proves it.  Asked before its text is written
   over: in doubt it is the user's. */
int wpe_ckrec_birth_before_run(const WpeCkRecord *r, const WpeSeen *look);
int wpe_ckrec_text_before_run(const WpeCkRecord *r, const WpeSeen *look);
/* Did the run give this new name to a file that is older than the run and has another name elsewhere?  Its text is not
   the run's; r takes the name away while the other one stands. */
int wpe_ckrec_is_linked_in(WpeCkRecord *r, const char *path);
/* Was the object @look is of changed after the run began? */
WPE_CK_RESULT int wpe_ckrec_written_in_run(const WpeCkRecord *r, const WpeSeen *look);
/* The row of a name that was a link, and leads elsewhere now or is a file. */
#define WPE_CK_ROW_LINK "[AI] link changed"
/* Where the link at this name led when the run began, or NULL when no link was there or nobody read it. */
WPE_CK_RESULT const char *wpe_ckrec_link_then(WpeCkRecord *r, const char *path);
/* May a revert put the checkpoint's copy back?  Gives the image's number. */
WPE_CK_RESULT int wpe_ckrec_may_restore(WpeCkRecord *r, const char *path, int *image);
/* How many places were left unseen: notes of both moments and paths nobody
   can say anything about. */
WPE_CK_RESULT int wpe_ckrec_unseen(WpeCkRecord *r);
/* The names git ignores that exist now and did not at the checkpoint (the array is the caller's,
   the names the record's).  Returns how many, -1 when memory ran out. */
int wpe_ckrec_ignored_made(WpeCkRecord *r, const char ***names);
/* 1 when nothing was left unseen. */
WPE_CK_RESULT int wpe_ckrec_whole(WpeCkRecord *r);

/* The files the checkpoint holds a before image of, in the order of the images, each once: the list the
   checkpoint's folder keeps for the question about dropping it.  @names is malloc'd with malloc'd names. */
int wpe_ckrec_held_names(WpeCkRecord *r, char ***names);
/* The names that were links when the run began and hold no image: wpe_ckrec_link_then says where each led.  @names as above. */
int wpe_ckrec_link_names(WpeCkRecord *r, char ***names);
/* The verdict the list of a kept review gives a path (we_ai_kept.h): there is no record of that run to judge it. */
WpeCkVerdict wpe_ckrec_verdict_kept(WpeCkVerdictKind kind, const char *path, int image);
/* Is this a kind of verdict r leaves alone and says so (moved, linked, replaced ...)? */
int wpe_ckrec_kind_is_kept(WpeCkVerdictKind kind);
/* One of those that the file-by-file review asks about all the same: it may be the run's doing or the
   user's, and his word for that one file decides. */
int wpe_ckrec_kind_asks(WpeCkVerdictKind kind);
/* That question: what it is about, and what his two keys do. */
int wpe_ckrec_asks_question(char *out, size_t n, WpeCkVerdictKind kind, const char *shown);
/* Is the path of a verdict of this kind not there now (so Alt-T has nothing to open)? */
int wpe_ckrec_kind_is_gone(WpeCkVerdictKind kind);

/* The checkpoint's side as text, one line for each thing it knows, so a run that is cut off by the editor's
   end can be judged by the next editor.  wpe_ckrec_then_lines is all of it, malloc'd, NULL out of memory;
   wpe_ckrec_path_lines is what is known of one path now ("" for nothing), to be added behind it: the line that
   comes last counts.  A name may hold any byte. */
char *wpe_ckrec_then_lines(const WpeCkRecord *r);
char *wpe_ckrec_path_lines(WpeCkRecord *r, const char *path);
/* Take one such line, without its line break, into a record begun for the workspace @root, which was opened as
   @as (the same folder by another name, or NULL).  The text is read as foreign: a line that is not whole, a
   number out of its range, a name that is not below one of the two (or that has ".." in it) is refused.  0, or
   -1 when the line was not taken. */
WPE_CK_RESULT int wpe_ckrec_take_line(WpeCkRecord *r, const char *root, const char *as, const char *line);
/* After a restart the system may give a disk another number.  Every look of the checkpoint's side that was
   made on @from is from now on one made on @to; a look on any other device stays as it is. */
void wpe_ckrec_change_device(WpeCkRecord *r, dev_t from, dev_t to);

/* What was not reached, each with its cause.  Returns the count. */
int wpe_ckrec_notes(const WpeCkRecord *r, WpeCkSide side, const WpeCkNote **notes);

/* The words: one function each, so no other file spells a word of them. */
const char *wpe_ckrec_row_text(const WpeCkVerdict *v);
int wpe_ckrec_sentence(char *out, size_t n, const WpeCkVerdict *v);
int wpe_ckrec_note_sentence(char *out, size_t n, const WpeCkNote *note);
int wpe_ckrec_note_trace(char *out, size_t n, const WpeCkNote *note, const char *stage);
int wpe_ckrec_more_notes(char *out, size_t n, int more);
int wpe_ckrec_more_sentences(char *out, size_t n, int more);
int wpe_ckrec_header(char *out, size_t n, int changes, int unseen);
/* What git work of the run left in git, which r keeps.  @ids: the first short names of the commits, at most
   WPE_CK_COMMITS_NAMED; @subject: the newest one's; @reset: how many `git reset --soft` takes back, 0 when it is
   not the right command; @printed: 1 when the assistant's commands said that they made every one of them, 0 when
   only the time is known and one may be the user's. */
#define WPE_CK_COMMITS_NAMED 3
int wpe_ckrec_commits_line(char *out, size_t n, int count, const char *const *ids, const char *subject, int printed);
int wpe_ckrec_branch_line(char *out, size_t n, const char *was, const char *now, const char *head);
int wpe_ckrec_moved_line(char *out, size_t n, const char *branch, const char *from, const char *to);
/* Why that line names no reset: for what the review has said already, because others may have the commits, or
   because git did not say whether they have.  The line gives the last two. */
typedef enum { WPE_CK_NO_RESET_PLAIN, WPE_CK_NO_RESET_PUSHED, WPE_CK_NO_RESET_UNSAID } WpeCkNoReset;
int wpe_ckrec_stays_line(char *out, size_t n, int count, const char *first, int reset, WpeCkNoReset why);
/* Each folder the checkpoint saw, with its bits then; one may be told twice. */
typedef void (*WpeCkFolderSay)(const char *path, mode_t was, void *data);
void wpe_ckrec_each_folder(WpeCkRecord *r, WpeCkFolderSay say, void *data);
/* The row of a file or a folder whose permission bits are others: "[AI] mode 0644 to 0755". */
int wpe_ckrec_bits_row(char *out, size_t n, int folder, unsigned was, unsigned now);
/* The last line of a revert after which a folder can still not be entered: it names the folder, never "ALL". */
int wpe_ckrec_last_line_closed(char *out, size_t n, const char *folder, int failed);
/* The line above the header of a run that the editor's end cut off. */
int wpe_ckrec_cut_off_line(char *out, size_t n, int files);
int wpe_ckrec_unseen_line(char *out, size_t n, int unseen);
int wpe_ckrec_last_line(char *out, size_t n, int failed, int kept, int unseen, int saved);
int wpe_ckrec_snapshot_line(char *out, size_t n);
int wpe_ckrec_private_folder_line(char *out, size_t n, const char *path);
#define WPE_CKREC_KEPT_ANSWER "Enter = next"      /* the end of that question: its one answer */
int wpe_ckrec_kept_question(char *out, size_t n, WpeCkVerdictKind kind, const char *shown);
/* The pane line for a write the editor learned of after it happened, with no copy of the file. */
int wpe_ckrec_wrote_sentence(char *out, size_t n, const char *path);
/* The pane line for a text a write kept in a .bak: one sentence per answer, said once per kept
   copy.  Returns 0 for the answers that keep nothing (NOTHING, HELD, OWN, ASK_TOOL).  @reason is
   NOT_CHECKED's cause; @from picks the words of EDITED (an image, or git's form of the file). */
int wpe_ckrec_kept_sentence(char *out, size_t n, WpeCkOld why, WpeCkSource from, const char *path,
                            const char *bak, const char *reason);
/* The refusal of a write that names a copy the run kept (@path) of the text of @of. */
int wpe_ckrec_kept_target_sentence(char *out, size_t n, const char *path, const char *of);
/* What a review row adds for every copy kept of @path's old text: " (kept: u.c.ai-bak, u.c.2.ai-bak)", each
 * by its own name; 0 and "" when none was kept. */
int wpe_ckrec_kept_row_note_of(WpeCkRecord *r, const char *path, char *out, size_t n);
/* The refusal: the old text is held nowhere and the copy could not be made.  The advice follows
 * the cause @err: room for a full disk, the name moved aside when it is taken, a writable folder. */
int wpe_ckrec_unkept_sentence(char *out, size_t n, const char *path, const char *bak,
                              const char *reason, int err);
/* The one sentence for the files the review does not list and the run changed. */
int wpe_ckrec_quiet_sentence(char *out, size_t n, const char *const *names, int count);

#endif
