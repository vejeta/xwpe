/* we_write.h -- the one owner of "write the user's text, and what happens
   when the write fails".
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   A write of the user's text has one of three outcomes, every caller reads
   it, and nothing a caller does afterwards assumes WRITTEN unless it is.  A
   failed write of the user's own file leaves the file as it was when the
   backup copy was made and put back; otherwise the sentence says the file
   may be cut short and names the backup.  The user is told once, by this
   owner, in one sentence with the path and the reason.  The companion
   .bak copy is made here, private, and counted as made only when every
   byte reached the disk. */

#ifndef WE_WRITE_H
#define WE_WRITE_H

#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "we_path.h"
#include "we_seen.h"

/* A caller tests the status, never a number: WRITTEN is 0, so `!= WRITTEN`
   reads "the text is not on disk" and a window that has nothing to write
   (a file manager, no window found) is WRITTEN, not FAILED, so Close still
   closes it. */
typedef enum {
 WPE_WRITE_WRITTEN,     /* the file holds the text, closed and flushed; also
                           "nothing to write", with path[0] == '\0' */
 WPE_WRITE_DECLINED,    /* the user said No to a question the write asked */
 WPE_WRITE_FAILED       /* err and path say why and where */
} WpeWriteStatus;

/* Who owned a copy and who owned its original, when a copy was not given a
   setuid or setgid bit because they differ.  other_owner: the user differs
   (setuid and setgid are both dropped); other_group: the user is the same and
   the group differs (setgid is dropped).  The ids are the two that were
   compared. */
typedef struct {
 mode_t dropped;      /* the set-ID bits left off for this reason; 0 = none */
 int   other_owner;
 int   other_group;
 uid_t uid_copy, uid_src;
 gid_t gid_copy, gid_src;
} WpeModeOwners;

/* What a change of mode could not keep.  The editor gives a file every
   permission bit the system takes and names the special bit (setuid, setgid,
   sticky) it does not, instead of failing the copy or losing the bit in
   silence.  A bit the system refuses and a bit it drops are told apart by
   @err, and said alike. */
typedef struct {
 mode_t lost;       /* the special bits asked for and not on the file afterwards */
 int    err;        /* errno of the call that refused them; 0 when a call returned 0
                       and the bit was absent anyway */
 gid_t  gid;        /* the file's group, read back */
 int    in_group;   /* the caller is in that group */
 int    changed;    /* a call succeeded: a failure after it is not "nothing was changed" */
 int    unsure;     /* the file could not be read after the write, so @lost is what the
                       write may have cleared, not what it was seen to clear */
 WpeModeOwners owners;  /* a bit dropped on purpose because the copy has another owner or group */
 mode_t asked;      /* the special bits the call asked for */
 int    unreached;  /* a change of mode by name: the name could not be reached, no call was made */
 int    replaced;   /* a change of mode by name: another file had taken the name since it was
                       read; that file was not the one whose bits were read */
 int    replaced_unsure; /* with replaced: the file was not proven to be the one named, and not proven
                       another either (no birth time): the sentence says "changed or replaced" */
 mode_t replaced_kind; /* with replaced: S_IFMT of what holds the name after the call (S_IFLNK
                       for a link); 0 when nothing does or it is not known.  It says what is
                       at the name now, not what the call reached: with changed set it is no
                       proof of what was changed. */
} WpeModeKept;

/** The file a window read, as the system knows it: one record of the owner of
    "is this the object I saw" (we_seen.h).  A window remembers it from the
    moment it read its file, so a Save writes into that file or asks, and never
    decides by looking at the name again; the judge says SAME, OTHER or UNSURE
    and no caller reads a number.  known == 0 for a window that read no file (a
    new one, a clipboard, a file that did not exist). */
typedef WpeSeen WpeFileIdentity;

/** What a name was, itself and not what it leads to, when the user was shown
    it: a record of the owner of "is this the object I saw" with the text of a
    link (we_seen.h).  Not known when no one looked (Ctrl-F9, a caller with
    no dialog). */
typedef WpeSeenName WpeNameSeen;

/** The argument that is the file the user was shown (the Attributes dialog,
    Ctrl-F9): a WpeSeen, or NULL.  The build accepts incompatible pointers, so
    a struct stat handed over in its place would compile and be compared by
    number; through this check it does not compile.  The calls of
    wpe_write_set_perm, wpe_write_set_perm_seen, wpe_write_add_perm and
    wpe_fileop_chmod_shown go through it. */
#define WPE_SHOWN_RECORD(p) _Generic((p), const WpeSeen *: (p), WpeSeen *: (p), void *: (p))

/** Why a file that is not proven to be the one the window read is refused
    with Save As as the way out and not asked about (the reason the sentence
    gives).  ASKABLE is no refusal: a plain file of the user's own, which the
    user is asked about. */
typedef enum {
 WPE_UNSURE_ASKABLE,
 WPE_UNSURE_SPECIAL_BITS,    /* it has a setuid, setgid or sticky bit */
 WPE_UNSURE_OTHER_OWNER,     /* it belongs to another user */
 WPE_UNSURE_NOT_REGULAR      /* it is not a regular file */
} WpeUnsureWhy;

/** A text by its SHA-256, as 64 lower-case hexadecimal digits and an end.
    known 0: no one could read the text, and nothing is compared. */
#define WPE_WRITE_DIGEST_HEX 65
typedef struct {
 int  known;
 char hex[WPE_WRITE_DIGEST_HEX];
} WpeWriteDigest;

/** What a caller saw at a name before it asked the user or decided to write:
    whether a file was there and, if so, which one (device and inode), how many
    names it had and whether it was a regular file.  The write owner holds the
    file it opens up against this, so a file put under the name afterwards (a
    swapped file, a hard link made in the meantime) is refused and never
    written into.  judged == 0 means no one looked and nothing is compared;
    judged == 1 with exists == 0 means the name was free, and the write must
    make the file or be refused. */
typedef struct {
 int     judged;
 int     exists;
 WpeSeen seen;       /* the look at the name itself, judged against the opened file */
 nlink_t nlink;
 int     regular;
 WpeWriteDigest old_text;  /* with WPE_WRITE_OLD_TEXT_HELD: the text the caller judged held
                              elsewhere, by its digest */
 int     target_is_kept_copy; /* the caller's record says this very name is a copy it kept of
                              someone's text: nothing is opened (o->kept_copy_target) */
} WpeWriteExpect;

typedef struct {
 WpeWriteStatus status;
 int err;                        /* errno of the failure, else 0 */
 int other_file;                 /* the name leads to another file than the one the
                                    window read: nothing was written, the save is
                                    refused (the file is not the user's own) */
 int unsure;                     /* with other_file, swapped or ask_overwrite: the file
                                    could not be proven to be another one, only not
                                    proven to be the one seen (its stamps moved and
                                    the system has no birth time to settle it).  The
                                    sentence says "changed or replaced", never "another
                                    file took the name" */
 WpeUnsureWhy unsure_why;        /* with other_file and unsure: why no question is asked */
 int changed_while_asked;        /* with other_file: the user had said Yes about one
                                    file, and by the time of the write the name led
                                    to yet another: the sentence says so */
 int not_regular;                /* a write with no one to ask found something that is
                                    not a regular file (a device, a terminal, a pipe)
                                    under the name: nothing was written */
 mode_t not_regular_kind;        /* with not_regular: S_IFMT of what was found (S_IFIFO,
                                    S_IFCHR, S_IFSOCK, ...); 0 when it is not known.
                                    Read from the file's own mode, never from an errno */
 int not_regular_tty;            /* with not_regular: it is a terminal (isatty on the
                                    opened file), said as "a terminal" */
 int planted;                    /* a copy under a name the editor chose (.ASV, .ESV, the
                                    post-edit copy): something that is not an old copy of
                                    ours (a link, another user's file, a folder) holds the
                                    name, so nothing was made and nothing written */
 int no_place;                   /* a file of the editor's own folder: there is no folder to
                                    put it in (no home folder, no run folder), so nothing
                                    was made and nothing written */
 int vanished;                   /* the caller looked at a file and it was removed before
                                    the open: nothing was made and nothing written */
 int swapped;                    /* the file the write reached is not the one the caller
                                    looked at (another file under the name, or a name
                                    that was free and is not): nothing was written */
 int gained_name;                /* the file has more names than when the caller looked:
                                    nothing was written */
 mode_t file_off;               /* a failed write left no backup to put back: the
                                    special bits the file had and, read back from
                                    the file, no longer has (0: none, or unknown) */
 int ask_overwrite;              /* a plain Save found another file under the name and
                                    wrote nothing: the caller asks the user (owner-internal
                                    between the two passes of a Save) */
 WpeFileIdentity asked;          /* with ask_overwrite: the file the user is asked about */
 WpeFileIdentity written;        /* the file that holds the text after WRITTEN, new
                                    or old: the window's file from now on */
 int created;                    /* with WRITTEN: nothing was at the name, the write made the file */
 int made_again;                 /* a plain Save made the file its window had read: it was gone */
 char path[WPE_PATH_SIZE];       /* where the text went, or the file that refused it */
 int backup_err;                 /* the .bak could not be opened; the write went on */
 int backup_stopped;             /* the .bak was opened and not completed: the save was refused */
 int replaced;                   /* the name led to another file by the time the backup read
                                    it: nothing was written, the save is refused */
 int replaced_by_link;           /* the open of a name that is never followed (WPE_WRITE_NOFOLLOW)
                                    failed and the name is a link: err is ELOOP, whatever
                                    the system called the refusal; nothing was created */
 int way_is_a_link;              /* a folder on the way to a judged place is a link now
                                    (WPE_WRITE_PLACE_JUDGED): nothing was written */
 int restore_err;                /* the write failed after the open and the old content
                                    is not back: the restore's errno, or ENOENT when
                                    no .bak was made (bak_path is then "") */
 int read_only;                  /* the window is read-only: nothing was tried */
 int no_answer;                  /* the folder did not answer in time: nothing was tried */
 int asked_no_more;              /* ... and no further child is sent to ask it */
 int not_a_file;                /* the window has no file behind it (the assistant's
                                    composer, its pane, a report): nothing was tried,
                                    the sentence points to Save As */
 int kept;                       /* a copy went elsewhere: kept_path */
 char kept_path[WPE_PATH_SIZE];
 char bak_path[WPE_PATH_SIZE];   /* the .bak made in this call, else "".  With
                                    WPE_WRITE_OLD_TEXT_HELD it is the safety copy under the
                                    editor's own name: "" once the write is done, and set
                                    only when that copy could not be taken away or holds
                                    the text a failed write could not put back */
 int old_text_changed;           /* with WPE_WRITE_OLD_TEXT_HELD: the old text read for the
                                    copy is not the text the caller judged: nothing was
                                    written and no copy is left */
 int copy_required_unmade;       /* with WPE_WRITE_BACKUP_REQUIRED: the copy could not be
                                    made (backup_err says why): nothing was written */
 int held_no_copy;              /* with WPE_WRITE_OLD_TEXT_HELD: no safety copy could be made, the
                                    old text was proven to be the one judged held and the write
                                    went on without a copy: a failure after the cut cannot put
                                    the file back, and its sentence says where the text is: the
                                    checkpoint's, which `r` puts back (the text just before this
                                    write may be the run's own last write, which `r` does not) */
 int kept_copy_target;           /* the caller said this name is a copy it kept: nothing was
                                    opened or written */
 unsigned long byte_sum;         /* the window's digest of the bytes that went to the file, taken
                                    as they were written and never read back; 0 for a file over
                                    the compare limit (64 MB) or a write that did not finish */
 WpeWriteDigest wrote;           /* a text written by wpe_write_save_text: the digest of the
                                    bytes that went to the file, known only when WRITTEN */
 char keep_name[WPE_PATH_SIZE];  /* the name the window keeps (Save As), else "" */
 WpeModeKept file_kept;          /* the special bits the saved file did not keep
                                    (lost == 0: all kept, or it had none).  The
                                    .bak is never given them, so it has no such
                                    record. */
 WpeModeKept file_stays;         /* the special bits a copy was to drop and, read back
                                    after the text, still has (lost) and why the call
                                    that was to drop them failed (err): a copy over a
                                    file the user does not own.  lost == 0: none */
 WpeModeKept restore_kept;       /* the same for a restore by write-back after a
                                    failed write: the old content is back and
                                    these bits could not be put with it (lost == 0
                                    when restored by rename, when the restore
                                    failed, or when the file had none) */
} WpeWriteOutcome;

/* What the user is told after the failure, beside the path and the reason. */
typedef enum {
 WPE_WRITE_THEN_KEPT,        /* "Your text is still in the window." */
 WPE_WRITE_THEN_NAME_KEPT,   /* "The window keeps its name t.c." */
 WPE_WRITE_THEN_NO_BUILD,    /* "The build was not started." */
 WPE_WRITE_THEN_NO_PRINT,    /* "Nothing was printed." */
 WPE_WRITE_THEN_NO_PROJECT,  /* "No project was created." */
 WPE_WRITE_THEN_PROJECT_KEPT,/* "The project list is still in its window." */
 WPE_WRITE_THEN_NO_OPTIONS,  /* "The options were not saved." */
 WPE_WRITE_THEN_USER_KEYS_STAY, /* "Your own settings (hook, engine command,
                                  endpoints, dial) are still in it; take them
                                  out before you share the file." */
 WPE_WRITE_THEN_NOTHING_MORE, /* nothing: the caller has no text of the user's
                                  to keep (the assistant's write: the file is as
                                  it was, and the sentence says so itself) */
 WPE_WRITE_THEN_PUT_BACK,     /* a revert: it puts text back and says "Cannot put
                                  back", never advice about Save As */
 WPE_WRITE_THEN_NOTHING_SAVED, /* "Nothing was saved." */
 WPE_WRITE_THEN_KEY_NOT       /* "The settings were saved, the key was not." */
} WpeWriteThen;

/* Whoever drops the outcome of a write has lost the news that the text is
   not on disk. */
#define WPE_WRITE_RESULT __attribute__((warn_unused_result))

/* The room for the sentence the owner builds: a path twice, a reason and
   the follow-up. */
#define WPE_WRITE_SENTENCE_MAX (2 * WPE_PATH_SIZE + 256)

struct FNST;
struct stat;

/* The identity of the file a window read (FENSTER.file_id).  Taken from the
   descriptor that read it (take), forgotten for a window that has no file
   (forget), or by name for a window that read a copy of its file (of_name:
   the recovery, which read the .ESV). */
void wpe_write_identity_take_fd(WpeFileIdentity *id, int fd);
void wpe_write_identity_forget(WpeFileIdentity *id);
int  wpe_write_identity_of_name(const char *dir, const char *name, WpeFileIdentity *id);
/* A window takes the identity a write reported (WpeWriteOutcome.written), and
   three questions about a look made now (we_seen.h): is this window's file
   proven to be that object (is), may it be that object (may_be: no proof
   against it, for finding the window of a file) and does the window know its
   file and fail to find it there (differs). */
void wpe_write_identity_set(WpeFileIdentity *id, const WpeFileIdentity *from);
/* The window's idea of its file is out of date and could not be renewed (a reload that was refused): no look
   matches it, so the next Save asks first, as for any change made outside. */
void wpe_write_identity_stale(WpeFileIdentity *id);
int  wpe_write_identity_is(const WpeFileIdentity *id, const WpeSeen *now);
int  wpe_write_identity_may_be(const WpeFileIdentity *id, const WpeSeen *now);
int  wpe_write_identity_differs(const WpeFileIdentity *id, const WpeSeen *now);
/* May a file that took a window's name be written on a Yes: a plain file of the
   user's own with no special bit.  Anything else the owner refuses at once. */
int  wpe_write_replacement_may_be_asked(const char *path);
/* The same rule for a caller whose write another program makes: 1 with the owner's
   refusal sentence for a replacement it would not write, 0 when it may be asked. */
int  wpe_write_replacement_refused_sentence(const char *path, int unsure, char *out, size_t n);

/* The user's own file. */
WPE_WRITE_RESULT int wpe_write_file(struct FNST *f, WpeWriteOutcome *o);
WPE_WRITE_RESULT int wpe_write_range(struct FNST *f, const char *path,
                                     int xa, int ya, int xe, int ye,
                                     int backup, WpeWriteOutcome *o);
/* The window saved and the user told: what F2 does.  @keep_name is the name
   the window had before a Save As, which a failed Save As leaves it under;
   NULL for a plain Save.  A plain Save writes into the file the window read
   (f->file_id); when the name now leads to another file it asks or refuses. */
int wpe_write_save(struct FNST *f, WpeWriteThen then, const char *keep_name);
void wpe_write_set_saved_hook(void (*fn)(struct FNST *f));
/* The same, with the outcome of the Save (the file written, the .bak made): the assistant's review
   learns a save of the user's own. */
void wpe_write_set_user_saved_hook(void (*fn)(struct FNST *f, const WpeWriteOutcome *o));
/* Told the file's path just before a Save writes it, so the review can see what the save writes over. */
void wpe_write_set_user_saving_hook(void (*fn)(const char *path));
/* A text going into a file says it is a long work that is never cut, and ends
   so (we_cancel.c, WPE_WORK_WHOLE): the editor fills these, a unit leaves them
   NULL.  A Save that is stopped would leave half a file; it only says it is
   working and keeps the keys typed meanwhile. */
extern void (*wpe_write_work_begin)(const char *what);
extern void (*wpe_write_work_end)(void);
/* Has the user stopped the copy that runs?  Asked per block by a stoppable copy only. */
extern int (*wpe_write_work_stop)(void);
/* The same between two single calls into a folder, which looks only when they are slow. */
extern int (*wpe_write_work_step)(void);
int wpe_write_copy_fd_stoppable(int from, int to, int *read_failed);
/* A window the editor writes itself (the assistant's composer and pane, a
   named report) has no file behind it: its title is a label, never a name.
   The owner refuses to write it under that title (a Save, a copy for the
   emergency or autosave), and the quit and close prompts do not ask about
   it.  A Save As to a name the user types writes there and makes the window
   that file's.  wpe_write_window_is_a_file says whether a window has a file. */
void wpe_write_window_set_not_a_file(struct FNST *f);
int  wpe_write_window_is_a_file(const struct FNST *f);
/* A window whose text came from a pipe (or from a descriptor the editor was
   started with) has no name to write back to: its title is where the text
   came from.  The owner refuses every write of it under that title, like a
   label's, but the close and quit prompts do ask about it once the user has
   typed (wpe_write_window_asks_at_close), and its frame says where the text
   came from (WpePipeMark).  Save As makes it a file's window and both go. */
typedef enum {
 WPE_PIPE_MARK_DONE = 0,     /* "[pipe]": all the writer sent is here */
 WPE_PIPE_MARK_READING,      /* "[pipe reading]": the pipe is still being read */
 WPE_PIPE_MARK_CUT           /* "[pipe cut]": the text stops before the writer did */
} WpePipeMark;
void wpe_write_window_state_forget(struct FNST *f);
void wpe_write_window_set_from_pipe(struct FNST *f);
int  wpe_write_window_is_from_pipe(const struct FNST *f);
/* A window File > New made has the placeholder title "Noname" and no name of
   the user's: with a pipe's window it is a window with no name
   (wpe_write_window_has_no_name), which the quit, the close and Save All
   never write, and which Save As makes a file's.  Two windows with a name
   would write one file when it is the same name or the same object. */
void wpe_write_window_set_unnamed(struct FNST *f);
/* What a window knows of its file: the look at it when it read it, and the
   count of the editor's own writes then (a write of another window moves the
   count, whatever the clock says).  A Save compares the file now with that
   and asks, or with wpe_write_many_set(1) leaves the window unwritten and
   marks it (FENSTER.write_refused). */
void wpe_write_window_read_file(struct FNST *f, const WpeSeen *seen);
void wpe_write_window_took_bytes(struct FNST *f, const WpeSeen *seen, const char *bytes, size_t len);
void wpe_write_window_wrote_file(struct FNST *f, const WpeFileIdentity *written,
                                 unsigned long digest);
unsigned long wpe_write_window_generation(const WpeFileIdentity *id);
void wpe_write_many_set(int on);
int  wpe_write_window_has_no_name(const struct FNST *f);
int  wpe_write_window_asks_at_close(const struct FNST *f);
void wpe_write_window_set_pipe_mark(struct FNST *f, WpePipeMark mark);
WpePipeMark wpe_write_window_pipe_mark(const struct FNST *f);
void wpe_write_window_test_from_pipe(struct FNST *f);
/* The special bits of the existing file @path, split by what a write onto it
   would do: @drops, the ones the copy will not keep, and @stays, the ones it
   cannot take off because the user does not own the file.  Both 0 when it is
   not a regular file, has none, or is the window's own file (given by its
   identity, or NULL for a block).  What the overwrite question names; a
   prediction by the rule of chmod, and the status row after the write says
   what happened. */
void wpe_write_overwrite_bits(const char *path, const WpeFileIdentity *own, mode_t *drops,
                              mode_t *stays);

/* A copy of a window's whole text under a name the editor chose beside the
   user's file (the autosave's .ASV, the emergency save's .ESV, the post-edit
   copy the hook works on).  An old copy of ours (a regular file of this user)
   is replaced; anything else under the name (a link, another user's file) is
   left alone and said (o->planted).  The new file is made with O_EXCL and
   O_NOFOLLOW, with the window's nine permission bits before its first byte,
   so a private file's copy is private from the start, and never given a
   special bit.  No .bak is made.  o->path is the file written. */
WPE_WRITE_RESULT int wpe_write_copy(struct FNST *f, const char *path, WpeWriteOutcome *o);
/* The same for the emergency copy, which replaces nothing: a name that is
   taken by anything is refused with o->planted and the caller takes the next. */
WPE_WRITE_RESULT int wpe_write_copy_new(struct FNST *f, const char *path, WpeWriteOutcome *o);
/* Write a window's text over the rescue copy it was recovered from, or over
   the oldest of @count copies when every name is taken: the text is written
   whole and synced under a temporary name first and takes the copy's name in
   one rename, only while the copy is still the file that was looked at, under
   the folder's lock.  A write that fails removes its own temporary file and
   touches no copy.  Return 0 when written (o->path is the copy), else -1. */
int wpe_write_copy_over(struct FNST *f, const char *path, const WpeFileIdentity *expect, WpeWriteOutcome *o);
int wpe_write_copy_give_way(struct FNST *f, char *const *paths, int count, WpeWriteOutcome *o);
/* The copies a window itself made or read in this session: the .ASV its
   autosave wrote last, and the .ESV it was recovered from.  Only these are
   removed when the window closes; a copy left by an earlier session, or one
   the user made, is never taken for ours.  Forgotten after each allocation
   of a window (wpe_write_copies_forget). */
typedef struct {
 WpeFileIdentity asv;
 WpeFileIdentity esv;
 time_t          esv_time;   /* when that .ESV was written: a file newer than it holds
                                work the recovered text does not have */
 char            esv_path[WPE_PATH_SIZE]; /* where it is: the window writes its next rescue
                                copy over it ("" for a window that was not recovered) */
 WpeFileIdentity rescue;     /* the rescue copy the end wrote for this window, the one a Save
                                that was running then (and finished) takes away again */
 char            rescue_path[WPE_PATH_SIZE]; /* where it is ("" when none was written) */
 WpeFileIdentity ahead;      /* the copy made before a Save went to a slow folder; it goes when
                                that Save is over */
 char            ahead_path[WPE_PATH_SIZE]; /* where it is ("" when there is none) */
} WpeWindowCopies;
/* What the editor tells this owner about its end, so a Save that is still
   running when SIGTERM, SIGHUP or a lost display asks for it can keep the
   user's text before the end's time limit cuts it: @asked says whether the end
   was asked for, @keep writes every window with unsaved text to its rescue
   copy (and names each in window->copies.rescue_path).  Both NULL: none. */
void wpe_write_set_end_hooks(int (*asked)(void), void (*keep)(void));
/* Name who copies the unsaved text of every window, and of @f, to the state
   folder before a write goes to a folder that took @ms milliseconds to answer
   (and names each copy in window->copies.ahead_path).  NULL: nobody. */
void wpe_write_set_ahead_hook(void (*ahead)(const struct FNST *f, long ms));
/* A Save that the end of the editor cut leaves a note in the state folder.
   The next start takes each note (one call, one note, removed as it is
   taken) and says it: @file is the file the Save was writing, @copy the rescue
   copy that holds its text ("" when none could be written).  A note whose
   editor still runs is not taken.  Return 1 for a note, 0 for none. */
int wpe_write_cut_save_take(char *file, size_t file_n, char *copy, size_t copy_n);
/* The sentence a start tells for such a note. */
int wpe_write_cut_save_sentence(char *out, size_t n, const char *file, const char *copy);
/* What tells whether a folder answers (wpe_far_answers_asked): a Save asks it
   before its first call on the folder, so a dead mount gets a sentence instead
   of an editor asleep in the kernel.  @spent (wpe_far_asks_no_more) tells when
   the sentence has to send the user elsewhere.  NULL: nobody is asked. */
void wpe_write_set_far_hook(int (*answers)(const char *folder, int ms),
                            int (*spent)(const char *folder));
/* 1 while the state folder is asked before the note of a Save the end may cut: an end
   already asked for must not give up that wait (wpe_far_set_end). */
int wpe_write_asks_for_note(void);
/**
 * wpe_write_window_silent - Is the window's file where nobody answers: its
 * folder, or, for a name that is a link, what the link leads to?
 * @f: a window; @answers: who asks (wpe_far_answers, or the Save's hook; NULL:
 * nobody is asked); @silent: receives the @n byte path that gave no answer.
 *
 * What the user gets: a Save and the autosave on a dead mount say so, where the
 * editor would sleep in the kernel and lose every window.
 */
int wpe_write_window_silent(const struct FNST *f,int (*answers)(const char *folder, int ms),
                            char *silent, size_t n);
/* What the autosave does about the window's folder. */
typedef enum
{
 WPE_AUTOSAVE_HEARD,        /* it answers: write the copy */
 WPE_AUTOSAVE_SILENT,       /* no answer, and the user has not been told yet */
 WPE_AUTOSAVE_SILENT_SAID   /* still no answer: nothing to say again */
} WpeAutosaveFolder;
/**
 * wpe_write_autosave_folder - wpe_write_window_silent for the autosave, which
 * the user did not ask for: a folder that gave no answer is left alone, without
 * a question, for a pause that doubles with each silence.  Any answer, one to
 * the user's own Save included, ends the pause.
 *
 * What the user gets: typing does not stop at each autosave on a dead mount,
 * and the bottom row tells him once.
 */
WpeAutosaveFolder wpe_write_autosave_folder(const struct FNST *f,
                                            int (*answers)(const char *folder, int ms));
/* The pauses behind it, on the caller's monotonic clock in milliseconds.
   note: @path gave no answer; 1 when this silence is new.  paused: is it being
   left alone?  forget: it answered. */
int wpe_write_unheard_note(const char *path, long now_ms);
int wpe_write_unheard_paused(const char *path, long now_ms);
void wpe_write_unheard_forget(const char *path);
/* The rescue copies that could not stand beside their files.  The end makes
   this editor's folder for them in the state folder (wpe_write_rescue_dir),
   and leaves a note so the next start names it.  Take: one note of a gone
   editor whose folder still holds a copy, removed as it is taken; return 1, or
   0 for none. */
void wpe_write_rescue_note(const char *folder);
int wpe_write_rescue_take(char *folder, size_t n);
int wpe_write_rescue_sentence(char *out, size_t n, const char *folder);
/* The list in that folder of each copy and the folder of its file; and the copy
   at @path made readable by this user alone. */
#define WPE_RESCUE_LIST "where-from.txt"
void wpe_write_rescue_list(const char *text, size_t len);
void wpe_write_rescue_private(const char *path);
/* No copy is left in that folder: it goes, with its list and its note. */
void wpe_write_rescue_undo(void);
void wpe_write_copies_forget(WpeWindowCopies *c);
/* Remove a copy when its window closes: only the file with identity @own (the
   one this window wrote or read this session), and only while it is still a
   regular file of this user.  A link at the name, another user's file, a file
   that took the name since, or an unknown @own leaves the name alone. */
void wpe_write_copy_remove(const char *path, const WpeFileIdentity *own);

/* Text that is not a window's rows. */
WPE_WRITE_RESULT int wpe_write_bytes_fd(int fd, const void *bytes, size_t len, WpeWriteOutcome *o);
WPE_WRITE_RESULT int wpe_write_text(const char *path, const char *text, WpeWriteOutcome *o);

/* A text written whole beside its file and put in the file's place only when
   it is all on the disk.  The user gets that a disk that fills up, or a quota,
   never leaves a cut file: the old one is as it was and the outcome says why.
   make writes @text into a new file (O_EXCL, O_NOFOLLOW, mode 0600 from its
   first byte, another name when one stands) beside @path, or beside the
   target of a link at @path (a link is refused when @flags holds
   WPE_WRITE_NOFOLLOW), flushes it and gives it the old file's mode and group;
   where no such file can be made (a read-only folder) nothing is written and
   the outcome says why.  commit renames it over the file, so a link lives; a
   file with another name too, or another user's, is written in place and put
   back from its old bytes if that fails.  drop removes an uncommitted file.
   Several files are made first and committed together by a caller that must
   keep them agreeing. */
/* The question before the write: may the file at @path be written?  The same
   judgement as wpe_write_stream_open_own makes (@own, @asked, the outcome),
   but nothing is cut: the file is looked at and left as it is (a file made
   only to be looked at is removed again).  Return: 0 when it may be written,
   or -1 with the outcome set as the stream open sets it (o->ask_overwrite
   with o->asked on the first pass, a refusal, or the system's reason). */
int wpe_write_judge_own(const char *path, int flags, const WpeFileIdentity *own,
                        const WpeFileIdentity *asked, WpeWriteOutcome *o);

typedef struct {
 char path[WPE_PATH_SIZE];     /* the file the user named */
 char target[WPE_PATH_SIZE];   /* the file replaced: the link's target when it is a link */
 char aside[WPE_PATH_SIZE];
 int made;
 int in_place;                 /* a file with another name too, or another user's */
 char *old;                    /* its old bytes, put back if the write fails */
 size_t old_len;
 int fd;                       /* the side file, open until the commit */
 int existed;                  /* the file was there: it keeps its mode */
 WpeSeen looked;               /* ... and this is the one that was looked at */
 int swapped;                  /* a write in place found another file under the name */
 int is_kept;                  /* the side file already has its kept name */
 char kept[WPE_PATH_SIZE];     /* after a failed commit: where the whole new text stays */
 WpeSeen written;              /* the file as the commit left it, for a holder of the file */
} WpeWriteAside;
WPE_WRITE_RESULT int wpe_write_aside_make(WpeWriteAside *a, const char *path, int flags,
                                          const char *text, WpeWriteOutcome *o);
WPE_WRITE_RESULT int wpe_write_aside_commit(WpeWriteAside *a, const char *text, WpeWriteOutcome *o);
/* A side file an editor that ended left beside @path (its name is the file's,
   the mark, a process number and a counter, nothing else): removed when it is
   a regular file of this user and the process is gone, by @alive, which the
   caller gives (the journal's own rule) and it is older than ten minutes.  A
   link is followed as a write follows it, so a side file beside the target
   goes too.  A copy kept because a save could not put the text in place
   (".xwpe-kept.") is the only whole copy of that text and is never removed:
   the return is how many there are, and the first is named in @kept.  Never
   read as options; no other name is touched. */
int wpe_write_aside_sweep(const char *path, int (*alive)(long long pid), char *kept, size_t kn);
void wpe_write_aside_drop(WpeWriteAside *a);

/* The editor's own folders and the files it keeps in them: the conversation,
   the before images and the recorded modes of a run, the lists git reads.
   A folder of the editor's own is one of four (the state folder, this
   run's private folder, the configuration folder, and the old ~/.xwpe the
   settings are moved out of); its base is resolved by
   name in we_places.c and followed, and only what is below it is judged.
   Nothing here takes a path: a caller names a kind, a folder below it and a
   file in it, so a name the editor did not judge cannot be written.

   The folders above the base are made 0700 if missing and never judged (a
   link there is the user's choice).  The base is opened as a folder,
   following a link, and judged on that descriptor: another user's folder or a
   file is refused, and one that others can read or write is made 0700.
   Below the base each component is made 0700 if missing and judged without
   following links: a link, another user's folder or a file is refused, and
   one that others can read or write is made 0700. */
typedef enum {
 WPE_OWN_STATE,     /* $XDG_STATE_HOME/xwpe (wpe_state_dir) */
 WPE_OWN_RUN,       /* the folder of this run (wpe_run_dir) */
 WPE_OWN_CONFIG,    /* $XDG_CONFIG_HOME/xwpe (wpe_config_dir) */
 WPE_OWN_LEGACY     /* <home>/.xwpe (wpe_legacy_dir), the migration's note */
} WpeOwnKind;

/* WPE_OWN_MAKE judges and makes what is missing; WPE_OWN_LOOK judges and
   tightens but never makes, so a reader never leaves a folder behind: a
   missing folder is o->err ENOENT with no sentence. */
typedef enum {
 WPE_OWN_MAKE,
 WPE_OWN_LOOK
} WpeOwnHow;

/* The path of a judged folder, for a caller that must name it to a child
   (git --pathspec-from-file, a mkstemp template).  It is an answer only:
   nothing accepts one back, so a path nobody judged cannot be written. */
typedef struct {
 char path[WPE_PATH_SIZE];
} WpeOwnDir;

/* Where the state folder is, by name alone: nothing on disk is looked at, so a
   caller can ask whether it answers before the first call on it.  Return 0, or
   -1 with no home folder. */
int wpe_write_state_path(char *out, size_t n);
/* This editor's folder for rescue copies (see wpe_write_rescue_note), made anew:
   never one that stood before.  -1 with d->path empty when it cannot be. */
int wpe_write_rescue_dir(WpeOwnDir *d);

/* Resolve and judge the folder of @kind, below it @sub (NULL, one component
   or two joined by '/'; no "." or ".."), as above.  Return 0 with d->path,
   or -1 with the outcome: o->no_place when there is no base at all (no home
   folder), o->planted with the component's path when something that is not
   the user's own folder is in the way (err EEXIST, ENOTDIR for a file), and
   o->err ENOENT for a LOOK at a folder that is not there. */
WPE_WRITE_RESULT int wpe_own_dir(WpeOwnKind kind, const char *sub, WpeOwnHow how,
                                 WpeOwnDir *d, WpeWriteOutcome *o);
/* A file of the editor's own: @leaf is one component (no '/', not "." or
   ".."; else EINVAL).  An old regular file of this user is replaced; anything
   else there (a link, another user's file, a folder) is left alone and said
   (o->planted).  The new file is made with O_EXCL and O_NOFOLLOW, 0600 from
   its first byte, so the inode written is one this call created.  @len bytes,
   NUL bytes included. */
WPE_WRITE_RESULT int wpe_write_own_bytes(WpeOwnKind kind, const char *sub, const char *leaf,
                                         const char *bytes, size_t len, WpeWriteOutcome *o);
/* The same file made BESIDE its place (@text whole, mode 0600, no link
   followed) and put in place later, for a caller that writes it together
   with another file.  make refuses a link, a folder or another user's file at
   the name; commit is a rename or a failure: never written in place, no kept
   copy.  An uncommitted one is removed with wpe_write_aside_drop. */
WPE_WRITE_RESULT int wpe_write_own_aside_make(WpeWriteAside *a, WpeOwnKind kind, const char *leaf,
                                              const char *text, WpeWriteOutcome *o);
WPE_WRITE_RESULT int wpe_write_own_aside_commit(WpeWriteAside *a, WpeWriteOutcome *o);
/* Remove what an editor that ended between the two left beside any file whose
   name begins with @lead, by the rule of wpe_write_aside_sweep: an editor
   that was killed leaves no key behind in a side file. */
void wpe_write_own_aside_sweep(WpeOwnKind kind, const char *lead, int (*alive)(long long pid));
/* Remove such a file: only a regular file of this user, else nothing. */
void wpe_write_own_remove(WpeOwnKind kind, const char *sub, const char *leaf);
/* Remove such a folder when it is empty and the user's own; one with anything
   in it, or one that is not there, is left alone. */
void wpe_write_own_remove_dir(WpeOwnKind kind, const char *sub);

/* A record of the editor's own that must never be found half written (the
   sandbox's journal of a running command): written private under a
   temporary name beside @path, flushed, renamed into place, the folder
   flushed.  @path is inside a folder of the editor's own.  The folder is
   made, a record taken away and a leftover of a killed write named by these
   four, so no other file renames, removes or makes a folder for a record. */
WPE_WRITE_RESULT int wpe_write_record(const char *path, const char *bytes, size_t len,
                                      WpeWriteOutcome *o);
/* The same without the flush to the disk: whole or not at all against a kill of the editor (the
   rename is atomic), but a power loss may lose it.  For a record whose loss costs a leftover folder
   and that is written at every start, where a flush is felt. */
WPE_WRITE_RESULT int wpe_write_record_unflushed(const char *path, const char *bytes, size_t len,
                                                WpeWriteOutcome *o);
/* Open a record that is there for adding only, closed on exec: for a process that outlives the editor and is handed it.
   The descriptor, or -1. */
int wpe_write_record_open(const char *path);
/* Add @bytes behind a record that is there: all of them, or none (a disk that is full leaves the record
   as it was).  Never makes a record, and never writes into one that is a link, that has a second name or
   that is not the user's own.  @flush: on the disk before this returns.  0, or -1. */
WPE_WRITE_RESULT int wpe_write_record_add(const char *path, const char *bytes, size_t len, int flush,
                                          WpeWriteOutcome *o);
int  wpe_write_record_folder(const char *path);
void wpe_write_record_remove(const char *path);
int  wpe_write_record_is_leftover(const char *name);

/* The folders a new file of a hook's change goes into: @rel_dir is made below the open folder
   @rootfd one component at a time, never through a link, and the path of each folder this call made is
   put in @made (at most @max, @n_made counts them).  0, or -1 with errno.  The second takes the folders
   it made away again, deepest first, and leaves one that is no longer empty; it says how many went. */
int wpe_write_folders_make(int rootfd, const char *rel_dir, char made[][WPE_PATH_SIZE], int *n_made, int max);
int wpe_write_folders_make_private(int rootfd, const char *rel_dir, char made[][WPE_PATH_SIZE], int *n_made, int max);
int wpe_write_folders_remove(int rootfd, char made[][WPE_PATH_SIZE], int n);
/** The folders made for one new file whose folder was not there. */
typedef struct {
 char (*made)[WPE_PATH_SIZE];      /* their paths below "/", in the order made; malloc'd */
 int n;
} WpeWriteWay;
/* Make the folder of the absolute path @file when it is not there, never through a link: 0, or -1 with errno and
   nothing left behind.  Once the file is written the folders stay (_keep); when it was not they go (_undo). */
int wpe_write_way_make(const char *file, WpeWriteWay *way);
void wpe_write_way_keep(WpeWriteWay *way);
void wpe_write_way_undo(WpeWriteWay *way);
/* The folder @rel_dir below the open folder @rootfd, opened one component at a time without following a
   link ("" gives @rootfd again).  The descriptor, or -1 with errno.  A file is then written into it with
   wpe_write_restore_text_at. */
int wpe_write_folder_open(int rootfd, const char *rel_dir);
/* Take away the file @leaf of the open folder @dirfd, never what a link at that name leads to.  0 (also when
   it was not there) or -1 with errno. */
int wpe_write_unlink_at(int dirfd, const char *leaf);
/* Make @leaf of the open folder @dirfd a link to @text by a rename, so the name is never empty.  0 or -1 with errno. */
int wpe_write_link_at(int dirfd, const char *leaf, const char *text);
/* Spell each part of the path @rel, which is there below the open folder @rootfd, as it is given: a disk that takes two
   spellings for one name (macOS) may hold it under the other.  Nothing where the disk tells them apart. */
void wpe_write_spell_below(int rootfd, const char *rel);

/** The name the new link has until it takes its own, by the pid of the process that makes it. */
#define WPE_WRITE_LINK_ASIDE "xwpe-link-%ld~"
/** The name an entry has between its two spellings, where the system renames in no other way, by the same pid. */
#define WPE_WRITE_SPELL_ASIDE "xwpe-name-%ld~"

/** wpe_write_save_text flag: a link at the end of @path is refused (the
    o->err is ELOOP, POSIX's word for O_NOFOLLOW on a link, and
    o->replaced_by_link is 1, on every system; callers read the flag), never
    followed.  For a name
    the caller has already resolved and judged, so that a link put there
    afterwards cannot lead the write elsewhere. */
#define WPE_WRITE_NOFOLLOW 1

/** wpe_write_save_text flag: the caller holds the text this write replaces
    somewhere else (the checkpoint can put it back), and says which text in
    expect->old_text.  What the user gets: no `.bak` appears beside a file the
    checkpoint can restore, and a `.bak` that is already there is never
    touched.  The safety copy that protects the write itself is made under a
    name of the editor's own (WPE_OWN_FMT_OLD), the old bytes are hashed as
    they are copied, and when they are not the text the caller judged nothing
    is written (o->old_text_changed).  The copy is taken away, by the
    descriptor that made it, once the text is on disk or put back.  Without a
    known digest in expect->old_text the write is refused the same way. */
#define WPE_WRITE_OLD_TEXT_HELD 2

/** wpe_write_save_text flag: the old text is copied to `<file>.ai-bak` (t.c
    becomes t.c.ai-bak), always that ending, and never to a Save's name
    (which always ends in .bak, so the two never meet).  A file already at
    that name (anything: a file of the user's, a folder, a link) is never
    removed or replaced: the copy takes the first free `<file>.2.ai-bak`,
    `<file>.3.ai-bak` ... and o->bak_path names the copy made.  For the copy
    an assistant's write keeps because nothing else holds the text: no two
    files share it, and the user's own t.bak is left alone. */
#define WPE_WRITE_BACKUP_WHOLE_NAME 4

/** wpe_write_save_text flag: the copy is the only file that will hold the old
    text, so a write that cannot make it is refused (o->backup_stopped, o->err
    and o->backup_err say why) and nothing is written.  Without it a Save goes
    on when its .bak cannot be created and says so.  For the assistant's write
    over a text no checkpoint holds: it never replaces your text with a text
    that leaves yours in no file. */
#define WPE_WRITE_BACKUP_REQUIRED 8

/** wpe_write_save_text and wpe_write_keep_old_text flag: @path is a place the caller
    resolved and judged, absolute.  What the user gets: its folder is reached without
    following a link and the file and its copy are opened there by name, so a program that
    puts a link in place of a folder after the check leads the write nowhere
    (o->way_is_a_link, nothing was written). */
#define WPE_WRITE_PLACE_JUDGED 16

/* A whole text written into a file of the user's, in every respect as a Save
   writes it: the old file is copied to its .bak first, the write never
   truncates before the old bits are read, the file's own setuid, setgid and
   sticky bits are put back after the text is on disk, and a bit that could
   not be kept is named in the outcome.  For what the assistant writes into
   the user's files.  @own is the identity of the window open on that file,
   or NULL when none is (then the file at the name is the file); a window
   whose file is not the one at the name is refused, with nothing written:
   this face has no one to ask, and a caller that can show the question asks
   first, as Save does.  A name that is not there is made with mode 0666 less the
   umask (WRITE_NEW_FILE_MODE), as every new file of the editor.

   With WPE_WRITE_NOFOLLOW the file is opened without waiting (a pipe with no
   reader is never waited for) and anything that is not a regular file is
   refused from its own mode (o->not_regular and o->not_regular_kind); a pipe,
   a socket or a device is never written.  @expect is what the caller saw at
   the name (NULL: nothing is compared): the file opened must be that file,
   with no more names than it had, and a name that was free must be made by
   this write; otherwise nothing is written (o->swapped, o->gained_name). */
WPE_WRITE_RESULT int wpe_write_save_text(const char *path, const char *text,
                                         const WpeFileIdentity *own, int flags,
                                         const WpeWriteExpect *expect, WpeWriteOutcome *o);
/* The same Save of a text, for a caller that can ask the user when the file
   the window read was replaced on disk by another plain file of the user's
   own (no setuid, setgid or sticky bit).  @asked NULL: the first pass, which
   writes nothing and sets o->ask_overwrite with the file in o->asked; the
   caller shows its question and, on a Yes, calls again with that identity in
   @asked, and the text is written as a copy (no special bit; the window takes
   the file as its own).  Any other file under the name, a program, another
   user's file or a file that is not a regular one, is refused as before. */
WPE_WRITE_RESULT int wpe_write_save_text_ask(const char *path, const char *text,
                                             const WpeFileIdentity *own, int flags,
                                             const WpeFileIdentity *asked,
                                             const WpeWriteExpect *expect, WpeWriteOutcome *o);
/** wpe_write_backup_name - The name a write with these flags gives its copy.
    @path: the file; @flags: as for wpe_write_save_text; @out, @n: receive
    the name.  Return: 0, or ENAMETOOLONG or ENOMEM (out is then "").
    What the user gets: the caller can ask, before a write, whether that name
    holds a text that must not be replaced, and can note the editor's own copy
    so the review never lists it.  Under WPE_WRITE_OLD_TEXT_HELD the name is
    the editor's own (WPE_OWN_FMT_OLD, pid and the file's own name, in the
    file's folder); under WPE_WRITE_BACKUP_WHOLE_NAME `<file>.ai-bak`;
    otherwise a Save's `.bak`.  A Save's
    name can be @path itself (a file called t.bak): that write makes no copy. */
int wpe_write_backup_name(const char *path, int flags, char *out, size_t n);

/** The backup_err of a Save whose copy would have ended in the assistant's
    .ai-bak because the user's SIMPLE_BACKUP_SUFFIX says so: the copy is
    refused, so the two kinds of name never meet, and the sentence says why. */
#define WPE_WRITE_BACKUP_SUFFIX_ERR 9001

/** wpe_write_assistant_copy_name - The same for the two copies the assistant
    or a hosted engine keeps (WPE_WRITE_OLD_TEXT_HELD, WPE_WRITE_BACKUP_WHOLE_NAME):
    made from the file's name alone, with no look at the folder.  Return: 0,
    ENAMETOOLONG, or EINVAL for any other flags (a Save's name needs the
    folder: wpe_write_backup_name). */
int wpe_write_assistant_copy_name(const char *path, int flags, char *out, size_t n);

/** wpe_write_keep_old_text - Copy a file to its `.bak` and write nothing.
    @path: the file; @flags: WPE_WRITE_BACKUP_WHOLE_NAME and
    WPE_WRITE_BACKUP_REQUIRED or 0 (WPE_WRITE_NOFOLLOW as for a write; with
    REQUIRED a copy that cannot be made is o->copy_required_unmade, as for a
    write); @expect: what the caller saw at the name, or NULL; @o:
    receives the outcome.  Return: 0 when the copy was made (o->bak_path is its
    name) or there was nothing to copy (no file, o->bak_path ""), else -1 with
    the outcome saying why (o->backup_err, o->backup_stopped, o->swapped,
    o->replaced ...).
    What the user gets: for a writer the editor does not write for (the
    hosted engine writes by itself), the old text is in its copy before the
    engine's write starts.  It is the first half of a Save and nothing else:
    the same refusals, the same private mode, the copy counted as made only
    when every byte reached the disk, and the file itself untouched. */
WPE_WRITE_RESULT int wpe_write_keep_old_text(const char *path, int flags,
                                             const WpeWriteExpect *expect, WpeWriteOutcome *o);
/** WPE_WRITE_NO_RECORDED_MODE as @recorded: no mode was recorded for the
    before image, so the file keeps the bits it has now. */
#define WPE_WRITE_NO_RECORDED_MODE ((mode_t)-1)
/* A revert: the before image's text (@len bytes, which may hold NUL bytes)
   put back with the twelve permission bits recorded with it (the nine before
   the text, the special ones after it is on disk), or, with
   WPE_WRITE_NO_RECORDED_MODE, with the bits the file has now: a file that
   only a command changed is never given another file's mode.  @path is a name
   the caller has already resolved; it is opened with WPE_WRITE_NOFOLLOW, so a
   link at its end is refused, and a pipe or a device is refused from its own
   mode.  @own and @expect as above.  A name that is not there is made as
   wpe_write_save_text makes it, with 0666 less the umask and then the
   recorded nine bits.  No .bak is made: the before image the text comes from
   is the copy. */
WPE_WRITE_RESULT int wpe_write_restore_text(const char *path, const char *text, size_t len,
                                            mode_t recorded, const WpeFileIdentity *own,
                                            const WpeWriteExpect *expect, WpeWriteOutcome *o);
/* The same restore, for a file named in a folder the caller holds open: @leaf is a name in @dirfd, never a
   path, and no part of the way to it is looked up again, so a folder swapped for a link since the caller
   opened it is not followed.  @expect is what the caller saw at the name; the name that was free must be
   made by this write (judged 1, exists 0).  The outcome's path is @leaf. */
WPE_WRITE_RESULT int wpe_write_restore_text_at(int dirfd, const char *leaf, const char *text, size_t len,
                                               mode_t recorded, const WpeFileIdentity *own,
                                               const WpeWriteExpect *expect, WpeWriteOutcome *o);

/* A file that is printed line by line (a project list, the options): the
   stream is opened here and closed here, and the outcome of the close says
   whether the last byte reached the disk.  A caller that goes through
   fprintf in between never judges the stream itself. */
WPE_WRITE_RESULT FILE *wpe_write_stream_open(const char *path, WpeWriteOutcome *o);
/* The same with a flag (WPE_WRITE_NOFOLLOW, defined below): a link at the
   name is refused instead of followed.  For a name a folder the user did not
   make can choose (the ./xwperc of a cloned project, its project list). */
WPE_WRITE_RESULT FILE *wpe_write_stream_open_flags(const char *path, int flags,
                                                   WpeWriteOutcome *o);
/* The stream of wpe_write_stream_open_flags for a file the caller holds:
   @own is the file it read or wrote last (NULL or not known: it holds none
   and the file at the name is the file).  When the name leads to another file
   nothing is opened or cut: the first pass (@asked NULL) sets
   o->ask_overwrite with that file in o->asked, and after a Yes the caller
   calls again with a copy of that identity in @asked, as
   wpe_write_save_text_ask.  A replacement that is a program, another user's
   file or not a regular file is refused (o->other_file).  The close reports
   the file it wrote in o->written. */
WPE_WRITE_RESULT FILE *wpe_write_stream_open_own(const char *path, int flags,
                                                 const WpeFileIdentity *own,
                                                 const WpeFileIdentity *asked,
                                                 WpeWriteOutcome *o);
WPE_WRITE_RESULT int wpe_write_stream_close(FILE *fp, WpeWriteOutcome *o);

/* The bytes of a copy, for the owner of names (we_fileop.c): the one byte
   loop, a private new file in a folder, the special bits put on after the
   data, and the file size limit as an error. */
int  wpe_write_copy_fd(int from, int to, int *read_failed);
int  wpe_write_create_private(int dirfd, const char *name, mode_t mode, int *fd);
/* The one place the editor changes a file's permissions.  Each returns 0 when
   the nine bits are on, whatever happened to the special bits (@k says), and
   the errno of a real failure otherwise.  set_special_bits is the copy's:
   no call at all when the mode has no special bit; sync_before_bits is what
   a caller does first, so the text is on disk before the bits are (0 when
   there is no bit to give, else the sync's errno, and then the bits are not
   set).  set_mode_fd is for an
   open file or folder.  set_perm and add_perm are for a name the user gave
   (the Attributes dialog, Ctrl-F9): the file is opened once, never through a
   link that took the name since, and the mode is read from and given to that
   very file, so its special bits are the ones it had.  set_perm replaces the
   nine permission bits; add_perm adds bits to the twelve.  set_perm takes the
   record the dialog took of the file it showed (a WpeSeen, NULL when none),
   add_perm the record of the file the window read (NULL when none): only that
   file, as wpe_seen_judge says, is changed.  add_perm refreshes that record
   when it succeeds, because the change moved the file's status-change time.
   When another file has taken the name, k->replaced says so and the errno is
   not 0. */
int  wpe_write_sync_before_bits(int fd, mode_t mode, int durable);
int  wpe_write_set_special_bits(int fd, mode_t mode, WpeModeKept *k);
int  wpe_write_set_mode_fd(int fd, mode_t mode, WpeModeKept *k);
int  wpe_write_set_perm(const char *path, const WpeSeen *shown, mode_t nine, WpeModeKept *k);
/* The same for a dialog that took wpe_write_name_seen of the name when it
   opened (NULL: not known, and then a link at the name is never claimed to
   have taken it). */
void wpe_write_name_seen(const char *path, WpeNameSeen *seen);
int  wpe_write_set_perm_seen(const char *path, const WpeSeen *shown, const WpeNameSeen *seen,
                             mode_t nine, WpeModeKept *k);
int  wpe_write_add_perm(const char *path, WpeFileIdentity *own, mode_t add, WpeModeKept *k);
/* A revert: the file that was just judged (@judged, the look the answer was made from) gets the twelve bits it had
   before.  It need not be readable; a special bit the system refuses is told in @k.  0, or the errno. */
int  wpe_write_put_bits_back(const char *path, const WpeSeen *judged, mode_t twelve, WpeModeKept *k);
#ifndef WPE_WRITE_DEFINING_SHOWN
# define wpe_write_set_perm(path, shown, nine, k) \
   wpe_write_set_perm((path), WPE_SHOWN_RECORD(shown), (nine), (k))
# define wpe_write_set_perm_seen(path, shown, seen, nine, k) \
   wpe_write_set_perm_seen((path), WPE_SHOWN_RECORD(shown), (seen), (nine), (k))
# define wpe_write_add_perm(path, own, add, k) \
   wpe_write_add_perm((path), WPE_SHOWN_RECORD(own), (add), (k))
#endif
int  wpe_write_caller_in_group(gid_t gid);
void wpe_write_kept_merge(WpeModeKept *to, const WpeModeKept *from);
/* "setgid bit", "setuid and setgid bits"; and why they were not kept. */
void wpe_write_bits_words(char *out, size_t n, mode_t bits);
void wpe_write_bits_reason(char *out, size_t n, const WpeModeKept *k);

/* --- SIGXFSZ: the one policy of every byte the editor writes ---------------

   A write past the file size limit (`ulimit -f`) ends the process, so it
   would take the editor and the text the user has not saved with it.
   Ignored for the length of the write, the same write is EFBIG: a failure
   the writer reports, and the editor goes on.  The pair lives here and not
   in we_write.c because the bytes it covers are written by more than one
   unit -- this owner's, the File Manager's copy of a file (we_fileop.c) and
   a trace line the user asked for (we_traceline.c) -- and one policy is spelled
   once.  Both halves are inline, so the count and the disposition to put
   back belong to the unit that writes; a half puts back what its partner
   found, which is what an outer guard of another unit put in place. */

/** One unit's guard: how many of its writes are open, and the disposition of
    SIGXFSZ to put back when the last of them ends. */
typedef struct {
 int held;
 struct sigaction saved;
} WpeWriteGuard;

/** wpe_write_guard_state - The one guard of the unit that writes. */
static inline WpeWriteGuard *wpe_write_guard_state(void)
{
 static WpeWriteGuard state;

 return(&state);
}

/**
 * wpe_write_guard_enter - Ignore SIGXFSZ for the length of the caller's write.
 *
 * What the user gets: a file size limit that is reached costs him the bytes
 * that did not fit, never the editor and the text still in it.  Only around
 * the write, and put back after, so a program the editor starts later does
 * not inherit an ignored signal.
 */
static inline void wpe_write_guard_enter(void)
{
 WpeWriteGuard *g = wpe_write_guard_state();
 struct sigaction ign;

 if (g->held++ > 0)
  return;
 memset(&ign, 0, sizeof ign);
 ign.sa_handler = SIG_IGN;
 sigemptyset(&ign.sa_mask);
 sigaction(SIGXFSZ, &ign, &g->saved);
}

/** wpe_write_guard_leave - Put SIGXFSZ back as wpe_write_guard_enter found it. */
static inline void wpe_write_guard_leave(void)
{
 WpeWriteGuard *g = wpe_write_guard_state();

 if (--g->held > 0)
  return;
 sigaction(SIGXFSZ, &g->saved, NULL);
}

/* The one message. */
void wpe_write_say(struct FNST *f, const WpeWriteOutcome *o, WpeWriteThen then);
int  wpe_write_sentence(char *out, size_t n, const WpeWriteOutcome *o, WpeWriteThen then);
/* What a save that worked could not keep, as a clause with no capital and no
   full stop ("the setgid bit was not kept: Operation not permitted"); 0 and
   "" when it kept everything. */
int  wpe_write_written_clause(char *out, size_t n, const WpeWriteOutcome *o);

#endif /* WE_WRITE_H */
