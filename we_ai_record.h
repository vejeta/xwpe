/* we_ai_record.h -- the rules of a talk's record, with no editor and no file in them.

   A folder's talk is kept in one file that several editors may hold open.  The record is made so that two copies of it
   join into one record whatever the order they are joined in, and joining twice changes nothing: every field joins as
   a greater name or as a union (see .delegation/DESIGN-talk-record.md).  The editor keeps and saves its record
   through this file only; a unit test joins every order of every small run of events.

   Plain C: no editor header, so a unit test links it alone. */
#ifndef WE_AI_RECORD_H
#define WE_AI_RECORD_H

#include "we_ai_session.h"

/* The session words an engine said it does not know, kept per record: the newest ones. */
#define WPE_REC_REFUSED_MAX 8
/* The session words a talk has had: the newest ones. */
#define WPE_REC_WORDS_MAX 8
/* The sources the talk read: the newest ones. */
#define WPE_REC_READ_MAX 64

typedef struct {
 int   role;                 /* wpe_ai_turn_role */
 char *text;
 char *name;                 /* made at the turn's birth: time first, so names order by birth */
} WpeRecTurn;

typedef struct {
 WpeRecTurn *t;              /* ordered by name */
 int         n;
 char       *cleared;        /* the name of the newest clear, or NULL: every turn named before it is gone */
 char       *read[WPE_REC_READ_MAX];     /* what was read: each source, with the name of the moment it was read ... */
 char       *read_at[WPE_REC_READ_MAX];  /* ... (a source read before the newest clear is gone); it may be WPE_AI_SESSION_READ_UNKNOWN */
 int         nread;
 char       *words[WPE_REC_WORDS_MAX];     /* the engine's session words, each with the name of the moment ... */
 char       *words_at[WPE_REC_WORDS_MAX];  /* ... it was recorded; the one offered is the newest that was not refused */
 int         nwords;
 char       *refused[WPE_REC_REFUSED_MAX];     /* session words the engine said it does not know ... */
 char       *refused_at[WPE_REC_REFUSED_MAX];  /* ... and the name of the moment it said so */
 int         nrefused;
} WpeRec;

/** Free what @r holds; it is empty afterwards. */
void wpe_rec_free(WpeRec *r);

/** Order two names by their birth: the time part (hex) first, then the name itself.  NULL is before every name. */
int wpe_rec_name_cmp(const char *a, const char *b);

/** Add a turn with a name of its own; a turn with that name is not added twice.  0 on success, -1 out of memory. */
int wpe_rec_add_turn(WpeRec *r, int role, const char *text, const char *name);

/** A clear named @name: every turn born before it, what was read and the session word go; a refusal of an older word
 *  is kept only for as long as it matters (see wpe_rec_join).  0, or -1 out of memory. */
int wpe_rec_clear(WpeRec *r, const char *name);

/** Note that @source was read at @at: the set only grows.  @source may be WPE_AI_SESSION_READ_UNKNOWN.  0, or -1. */
int wpe_rec_note_read(WpeRec *r, const char *source, const char *at);

/** Note every source of @text ("a; b", or the unknown mark) as read at @at: the live session's whole set, again. */
int wpe_rec_note_reads(WpeRec *r, const char *text, const char *at);

/** Room for a name. */
#define WPE_REC_NAME_MAX 64

/** The wall clock in milliseconds: what a name's time is made from (the one place the record reads a clock). */
unsigned long long wpe_rec_wall_ms(void);

/** When the file at @path was written, in milliseconds, 0 if it cannot be told: the time of the turns an older editor wrote. */
unsigned long long wpe_rec_file_ms(const char *path);

/** The greatest time any name of @r holds (turns, clear, sources, words, refusals), 0 for an empty record. */
unsigned long long wpe_rec_greatest_time(const WpeRec *r);

/** Make a name whose time is the greater of @now and @seen plus one: @seen is the greatest time an editor has seen. */
void wpe_rec_name_after(unsigned long long seen, unsigned long long now, unsigned editor, unsigned count, char *out, size_t n);

/** Make a name that is greater than every name @r holds, whatever the clock @now (ms) says.  @editor and @count make it
 *  unique among editors. */
void wpe_rec_name_new(const WpeRec *r, unsigned long long now, unsigned editor, unsigned count, char *out, size_t n);

/** The file this editor had seen is gone: that is a clear, named just after @last_seen, the newest turn it saw in the
 *  file (NULL when it saw none): its own newer turns stay.  0, or -1. */
int wpe_rec_clear_gone(WpeRec *r, const char *last_seen);

/** Join the turns an older editor wrote (no names) with ours: matched as a sequence (role and text in order); a match
 *  keeps our name, a turn that matches none gets a fresh name.  @count is the editor's counter.  0, or -1. */
int wpe_rec_adopt(WpeRec *r, int n, const int *role, char *const *text, unsigned long long now, unsigned editor, unsigned *count);

/** What was read, as "a; b" sorted (the unknown mark alone if any of it is not known), or NULL for nothing; malloc'd. */
char *wpe_rec_read_text(const WpeRec *r);

/** Record the session word @word, made at @born.  A word that was refused, or born before the newest clear, is not kept. */
int wpe_rec_set_word(WpeRec *r, const char *word, const char *born);

/** The session word to offer: the newest that was not refused, or NULL. */
const char *wpe_rec_word(const WpeRec *r);

/** The engine said it does not know @word, at @at: the word is dropped and never offered again; later words are not
 *  touched. */
int wpe_rec_refuse(WpeRec *r, const char *word, const char *at);

/** Is the talk one whose engine said it does not know its session, and which holds no other? */
int wpe_rec_ended(const WpeRec *r);

/**
 * Join @b into @a: @a becomes the record both of them describe.  The result does not depend on which was @a, and
 * joining the result with either again changes nothing.  @max_turns bounds the turns (the oldest go).
 * Return: 0, or -1 out of memory (@a then holds a record that is still valid).
 */
int wpe_rec_join(WpeRec *a, const WpeRec *b, int max_turns);

/** Do two records hold the same? 1 if so. */
int wpe_rec_equal(const WpeRec *a, const WpeRec *b);

#endif /* WE_AI_RECORD_H */
