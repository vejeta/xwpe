/* we_journal.h -- the one owner of the records the editor keeps for an editor
 * that ends without its end (a kill, a crash, the power).
 *
 * A record is a file in a folder of the editor's own.  It is written whole or
 * not at all, it names the editor that wrote it by pid, start time and boot,
 * and the next editor reads it strictly: its first line says the kind of
 * record and its version, its second says who wrote it.  An editor that is
 * still the same process is left alone; for any other the kind's own replay
 * runs, and the record is taken away.
 *
 *   XWPE-JOURNAL <kind> <version>
 *   owner <pid> <start> <boot>
 *   ...the kind's own lines...
 *
 * Three kinds use it: `watch` (what a command left in git's own places, we_gitwatch.c),
 * `room` (a private folder of a start of the editor's git, we_contain.c) and `run` (the
 * editor's temporary folder, we_rundir.c).
 * Nothing else decides whether a record's writer is alive, reads a record or
 * writes one.
 */
#ifndef WE_JOURNAL_H
#define WE_JOURNAL_H

#include <stddef.h>

#include "we_procid.h"

#define WPE_JOURNAL_MAGIC     "XWPE-JOURNAL"
#define WPE_JOURNAL_OWNER_TAG "owner"
#define WPE_JOURNAL_MAX       (64u * 1024u * 1024u)    /* the largest record, written or read */
#define WPE_JOURNAL_KINDS_MAX 8
#define WPE_JOURNAL_KIND_MAX  16
#define WPE_JOURNAL_BOOT_MAX  WPE_PROCID_BOOT_MAX      /* the kernel's boot id, with its NUL */
#define WPE_JOURNAL_OWNER_MAX (WPE_JOURNAL_BOOT_MAX + 64)

/* What a kind's replay answers: the record is finished with and removed, or it is kept
   (with whatever stands beside it) for a later start to try again. */
#define WPE_JOURNAL_DONE 0
#define WPE_JOURNAL_KEEP 1

/* The head the watch wrote before the records shared one: its own name and version, then the
   owner as three lines.  It is read as kind `watch`, version 0, so a record of an editor built
   before the move is neither destroyed under it nor left unreplayed after it. */
#define WPE_JOURNAL_LEGACY_NAME    "XWPE-WATCH-JOURNAL"
#define WPE_JOURNAL_LEGACY_VERSION "1"
#define WPE_JOURNAL_LEGACY_MAGIC   WPE_JOURNAL_LEGACY_NAME " " WPE_JOURNAL_LEGACY_VERSION
#define WPE_JOURNAL_LEGACY_KIND  "watch"

typedef void (*WpeJournalSay)(const char *line, void *data);
/* One kind's replay: @path is the record, @text its bytes (cut in place is allowed),
   @len their count.  WPE_JOURNAL_DONE: the record is removed after the call.
   WPE_JOURNAL_KEEP: it is left, and a later walk calls the replay again. */
typedef int (*WpeJournalReplay)(const char *path, char *text, size_t len, WpeJournalSay say, void *data);

/* Put @text whole at @path (inside a folder of the editor's own), or not at all.  0 or -1. */
int  wpe_journal_write_whole(const char *path, const char *text, size_t len);
/* The same without the flush to the disk, for a record written at every start whose loss only costs a
   leftover folder (the run folder's).  Whole against a kill; a power loss may lose it.  0 or -1. */
int  wpe_journal_write_unflushed(const char *path, const char *text, size_t len);
/* Add whole lines behind a record that is there, all of @text or nothing.  @flush: on the disk before
   this returns (what is written next relies on it).  A power loss may cut the last one that was not
   flushed, so a reader takes no line without its line break.  0 or -1. */
int  wpe_journal_add(const char *path, const char *text, size_t len, int flush);
/* Read a record whole: a regular file of the user's own that nobody else can write,
   not empty, not larger than WPE_JOURNAL_MAX.  0 with the malloc'd text, or -1 with @why. */
int  wpe_journal_read(const char *path, char **text, size_t *len, const char **why);
/* The one writer and the one reader of a record's file name: "<prefix><pid>-<n>", and, in a pid namespace
   other than the first of the boot, "<prefix><pid>.<ns>-<n>" with the namespace's inode as <ns> (@tag, from
   wpe_procid_pidns_tag).  The reader takes both forms (files of the first form are on users' disks), gives
   the pid and the tag ("" for the first form), and leaves a record of another namespace to its own: its pid
   is a number of another table.  A record of a container that is gone therefore counts as running until
   the next boot.  put: 0, or -1 when @out is too small.  take: 1 for a name of the shape, else 0. */
#define WPE_JOURNAL_TAG_MAX 32
int  wpe_journal_name_put(const char *prefix, long pid, const char *tag, unsigned seq, char *out, size_t n);
int  wpe_journal_name_take(const char *name, long long *pid, char *tag, size_t n);
/* The owner line of this editor: "owner <pid> <start> <boot>", no newline.  The start word is
   the bare decimal on Linux and a letter and the decimal elsewhere (wpe_procid_start_put). */
void wpe_journal_owner_put(char *line, size_t n);
/* The one parser of an owner line already split into words @w (@n of them, the first "owner").
   1 and the three facts (the boot word decoded into @boot of @bn bytes), else 0.  A record's
   head and a kind's own header both ask it, so the grammar of the line is written once. */
int  wpe_journal_owner_take(char **w, size_t n, unsigned long long *pid, WpeProcidStart *start,
                            char *boot, size_t bn);
/* Is the editor with these three facts still the same process?  Another boot, a pid
   that is gone, or a pid with another start time is not.  The only definition. */
int  wpe_journal_owner_alive(unsigned long long pid, const WpeProcidStart *start, const char *boot);
/* The same for a program a record names that is not the editor: _put gives one word that says which process
   @pid is now (its start and this boot; WPE_JOURNAL_OWNER_MAX bytes hold it), _alive asks whether it is
   still that one.  _put: 0, or -1 when the system does not say.  _alive: 1, or 0 also for a word that is none. */
int  wpe_journal_program_put(long pid, char *word, size_t n);
int  wpe_journal_program_alive(long pid, const char *word);
/* Is @boot (a record's boot word) the id of another boot of this machine?  1 only for two real ids that
   differ: an editor of another boot is gone for sure, whatever its pid is now. */
int  wpe_journal_owner_other_boot(const char *boot);
/* This boot's name, the word the owner line carries ("-" where the system has none). */
void wpe_journal_boot(char *out, size_t n);
/* Register the replay of @kind (a second call for a kind replaces it).  0, or -1 when the table is full. */
int  wpe_journal_kind(const char *kind, WpeJournalReplay replay);
/* Look at every record of @folder once: a record of a running editor is left, of any other
   its kind's replay runs and it is removed unless the replay answers KEEP; a record that
   cannot be read (not the user's own, empty, too large) is said and removed, but one that cannot
   be opened is kept; a file that begins with no magic word (zeros, noise) is said and removed; a
   record that has the magic word and a head that does not parse, or of a kind nobody registered,
   is left as it is and nothing is said or acted on (a newer editor's bytes are not this one's to destroy); the temporary file
   of a write that was cut by a dead editor is removed. */
void wpe_journal_replay_all(const char *folder, WpeJournalSay say, void *data);

/* Show @see every record of @kind in @folder whose editor is running, this one's too: @text is its own copy,
   which it may cut.  Nothing is changed and nothing is said; a record that cannot be read is passed over. */
typedef void (*WpeJournalSee)(const char *path, char *text, void *data);
void wpe_journal_running_each(const char *folder, const char *kind, WpeJournalSee see, void *data);

/* A record may have a side folder, "<record>.d", for bytes that do not fit a line (the old bytes of
   a file an apply is about to overwrite).  The walk never reads it as a record: the record beside it
   decides, and one whose record is gone and whose writer is not running is removed.
   wpe_journal_side gives its path; _side_make makes it (private to the user); _side_put writes file @k
   of it whole; _side_get reads file @k (not empty); wpe_journal_remove takes away a record and its side
   folder (the regular files it holds, then the folder; anything else is left).  0, or -1. */
#define WPE_JOURNAL_SIDE_SUFFIX ".d"
int  wpe_journal_side(const char *path, char *dir, size_t n);
int  wpe_journal_side_make(const char *path, char *dir, size_t n);
int  wpe_journal_side_put(const char *path, unsigned long k, const char *bytes, size_t len);
int  wpe_journal_side_get(const char *path, unsigned long k, char **bytes, size_t *len);
void wpe_journal_remove(const char *path);

/* What the first two lines of @text say (or, for the older head of WPE_JOURNAL_LEGACY_MAGIC,
   the first four).  1 when they are a record's head (kind and version, owner), else 0.
   @kind receives the kind. */
int  wpe_journal_head(const char *text, char *kind, size_t kn, unsigned long *version,
                      unsigned long long *pid, WpeProcidStart *start, char *boot, size_t bn);
/* Is the editor that wrote @text still running?  1, else 0 (also for a head that does not parse). */
int  wpe_journal_text_alive(const char *text);

/* The words a record's lines are made of: a byte that is not printable ASCII (and %, ! and ~)
   is written as %XX, an empty word as a lone %. */
int    wpe_journal_byte_plain(unsigned char c);
size_t wpe_journal_word_put(char *out, size_t n, const char *s, size_t len);   /* bytes written, 0 when it does not fit */
size_t wpe_journal_word_decode(char *s);                                       /* in place; the length, or (size_t)-1 */
size_t wpe_journal_split(char *line, char **word, size_t max);                 /* single spaces; 0 when a word is empty */
int    wpe_journal_u(const char *s, unsigned long long *out);                  /* a decimal that fills the word: 0, or -1 */

#endif /* WE_JOURNAL_H */
