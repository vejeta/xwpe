#ifndef __WE_ENDWORK_H
#define __WE_ENDWORK_H
/*-------------------------------------------------------------------------*\
  <we_endwork.h> -- The work that is pending when the editor ends

  Copyright (C) 2026 Juan Manuel Mendez Rey
  This is free software; see the file COPYING (GPL-2).

  One owner for the work the editor has in flight and for the one question
  that asks what to do with it before the editor ends.  Every part of the
  editor that can be busy names its own kind once, where it starts, and
  never again: the owner keeps the kinds, asks the one question, settles the
  answer, and writes the note of an end nobody was asked about.

  What the user gains: a quit is one question that says what it will do with
  everything that is going on, and never again a second window closed after
  the one that answered Esc, a debug session ended before the save question,
  or an end from outside that says nothing of the work it stopped.

  Nothing here reaches the screen, the windows or the assistant.  The box the
  question is shown in and the voice that says a start-up failure are hooks,
  as the window owner's are, so a unit test links this owner without the
  editor.

  Plain C: <stddef.h> only, so a unit test links it with the place, write,
  path and shown owners and nothing of the editor.
\*-------------------------------------------------------------------------*/

#include <stddef.h>

/* How many kinds the registry holds.  The kinds of the editor are seven
   (unsaved, ai-turn, ai-command, build, program, debug, ai-review) plus the
   wastebasket; a full table is a start-up failure said on the terminal, not
   a kind silently left out. */
#define WPE_ENDWORK_KINDS_MAX 16

/* The most a note of an end is: read no further than this, so a file at the
   note's name that is not a note costs one read. */
#define WPE_ENDWORK_NOTE_MAX (8 * 1024)

/* The room for one kind's sentence, in the form the screen shows. */
#define WPE_ENDWORK_LINE_MAX 256

/* What the answer of the question does with the work of one kind.  SAVED is
   work the answer can keep (a file with unsaved changes, changes of the
   assistant that are already in the files); KEPT is work the next start
   finds again (the breakpoints of a project); ENDED is work that cannot be
   kept and is ended when the editor goes (a build, a command, a turn);
   CHOICE is a question of its own, answered by a check box (the
   wastebasket). */
typedef enum {
 WPE_ENDWORK_SAVED,
 WPE_ENDWORK_KEPT,
 WPE_ENDWORK_ENDED,
 WPE_ENDWORK_CHOICE
} WpeEndworkFate;

/* One kind of pending work.  Every field but @keep and @settle is required:
   @id names the kind in the note and in the trace, @count says how much work
   is pending (0: nothing, and the kind is not part of the question), @say
   writes the sentence the user reads, @settle does what the answer said for
   a SAVED or a CHOICE kind, @keep leaves what the next start finds again for
   a KEPT kind (never for a SAVED one, whose @settle does that), and
   @ended_by names the function of the editor's teardown that ends an ENDED
   kind, so a reader of the note can find the code that ran.
   A kind is written with named fields, one kind per initializer: the static
   check (tests/check-session-end.sh, clause C10) reads the names. */
typedef struct {
 const char *id;
 WpeEndworkFate fate;
 int  (*count)(void);
 void (*say)(char *out, size_t n, int count);
 int  (*settle)(int answer);
 void (*keep)(void);
 const char *ended_by;
} WpeEndworkKind;

/* The id of the one kind whose single item keeps the box the editor has
   always shown for it ("File <name> NOT saved!"), instead of the box that
   lists what is pending. */
#define WPE_ENDWORK_UNSAVED_ID "unsaved"

/* What the box the question is shown in answers. */
typedef enum {
 WPE_ENDWORK_ANSWER_STAY,   /* Cancel: nothing is done and the editor stays */
 WPE_ENDWORK_ANSWER_SAVE,   /* the button that saves what can be saved */
 WPE_ENDWORK_ANSWER_DROP    /* the button that ends the editor and saves nothing */
} WpeEndworkAnswer;

/* What wpe_endwork_ask tells the caller that asked before ending. */
typedef enum {
 WPE_ENDWORK_STAY,          /* the editor must not end: nothing was done */
 WPE_ENDWORK_GO             /* it may: every settle and keep the answer asked for ran */
} WpeEndworkEnd;

/* Which box the question is: the one a single unsaved file has always had,
   or the list of everything that is pending. */
typedef enum {
 WPE_ENDWORK_ONE_FILE,
 WPE_ENDWORK_LIST
} WpeEndworkForm;

/* The question as the owner hands it to the box.  @lines are the pending
   kinds' own sentences, in registration order, each already in the form the
   screen shows (a control byte or a character that is not a character is
   spelled, never passed through); @ids names the kind each line came from.
   @save_shown is 1 when a SAVED kind is pending, so the box shows the button
   that saves; @default_answer is the button Enter takes, which is never one
   that loses work; @choice is the check box's state, which the box reads out
   to the user and writes back with the answer. */
typedef struct {
 WpeEndworkForm form;
 const char *title;
 const char **ids;
 const char **lines;
 int count;
 int save_shown;
 WpeEndworkAnswer default_answer;
 int choice;
} WpeEndworkQuestion;

/* The box: shows @question and returns what the user chose.  NULL takes the
   hook back; with no box there is no way to ask, so nothing is ended, the
   editor stays and the voice says why once. */
typedef WpeEndworkAnswer (*WpeEndworkBox)(WpeEndworkQuestion *question);
void wpe_endwork_box_set(WpeEndworkBox box);

/* The voice: says one line where the editor says its start-up failures (the
   terminal, before the screen is there).  NULL takes the hook back. */
typedef void (*WpeEndworkVoice)(const char *line);
void wpe_endwork_voice_set(WpeEndworkVoice voice);

/* The trace: one finished line of what the owner did, for the editor's own
   trace ($XWPE_UI_TRACE), so a row reads what happened without a screen:
   "endwork pending=<ids>", "endwork answer=<go|stay|save|drop>" and
   "endwork note=<wrote|shown|unreadable|refused>".  NULL takes it back. */
typedef void (*WpeEndworkTrace)(const char *line);
void wpe_endwork_trace_set(WpeEndworkTrace trace);

/* Why the editor ends, which the note says in the user's words.  The user's
   own quit is asked about and writes no note. */
#define WPE_ENDWORK_WHY_ASKED        0   /* the user asked, and was asked back */
#define WPE_ENDWORK_WHY_SIGTERM      1   /* the editor was asked to end */
#define WPE_ENDWORK_WHY_SIGHUP       2   /* the terminal was closed */
#define WPE_ENDWORK_WHY_INPUT_GONE   3   /* the terminal went away */
#define WPE_ENDWORK_WHY_DISPLAY_LOST 4   /* the display was lost */
#define WPE_ENDWORK_WHY_ERROR        5   /* the editor met an error */

/* What a look for a note found. */
typedef enum {
 WPE_ENDWORK_NOTE_NONE,        /* no note of this folder: nothing to show */
 WPE_ENDWORK_NOTE_SHOWN,       /* @out holds the lines to show; the note is gone */
 WPE_ENDWORK_NOTE_UNREADABLE,  /* a note that did not parse: gone, @out says so */
 WPE_ENDWORK_NOTE_REFUSED      /* a file at the name that is not ours: left, @out says so */
} WpeEndworkNote;

/* The kind's own registration, called by the part of the editor that owns
   that work at its start.  Return: 0, or -1 when the table is full or the
   kind is incomplete (said on the terminal through the voice). */
int  wpe_endwork_register(const WpeEndworkKind *kind);

/* How many kinds have work pending: the number of items the question is
   about, 0 when there is nothing to ask. */
int  wpe_endwork_pending(void);

/* Ask the one question and settle the answer.  Return: WPE_ENDWORK_GO when
   the editor may end (every settle and keep the answer calls for has run),
   or WPE_ENDWORK_STAY when it must not (every keep has run, so work an ask
   interrupted is offered again). */
int  wpe_endwork_ask(void);

/* Run every kind's keep without asking: the end nobody was asked about,
   where there is no answer to settle with. */
void wpe_endwork_keep_all(void);

/* The folder the editor was started in, which the note is of: the note of
   another folder is never shown and never removed.  Named once at the start;
   with no name the owner takes the folder it is in when it first needs one,
   which is the same folder unless an action of the editor changed it (a
   build runs where the code lives). */
void wpe_endwork_folder_set(const char *path);

/* Write the note of an end nobody was asked about: @why is one of the
   WPE_ENDWORK_WHY_ values, never WPE_ENDWORK_WHY_ASKED.  With no pending
   work no note is written, so a clean end leaves nothing behind. */
void wpe_endwork_note_write(int why);

/* The next start: read the note of the folder the editor was started in,
   remove it and put the lines to show in @out.  Return: one of the
   WPE_ENDWORK_NOTE_ values.  A note that does not parse is removed and
   reported; a file at the name that is not a regular file of this user at
   0600, or a note of another folder, is neither shown nor removed. */
int  wpe_endwork_note_take(char *out, size_t n);

/* The name of the note of @folder, in @out: <hash>.txt, where <hash> is the
   one hash that names a file below one of the editor's own folders by the
   place it belongs to (wpe_place_hash).  The folder it lives in is the write
   owner's (wpe_own_dir, WPE_OWN_STATE, "end-notes"), never built here.
   Return: 0, or -1 when @folder is empty or the name does not fit.  A row
   that plants something at the note's name asks here for the leaf. */
int  wpe_endwork_note_leaf(const char *folder, char *out, size_t n);

/* The words of one reason, as the note and the next start say them ("the
   terminal was closed"): never NULL, "the editor was asked to end" for a
   value nothing names. */
const char *wpe_endwork_why_words(int why);

/* For the unit test only: forget every kind, the hooks, the folder and the
   "said once" of a note that could not be kept, so a row finds the owner as
   a start of the editor does. */
void wpe_endwork_test_forget(void);

#endif /* __WE_ENDWORK_H */
