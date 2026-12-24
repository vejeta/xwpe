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
  answer and keeps what survives.

  What the user gains: a quit is one question that says what it will do with
  everything that is going on, and never again a second window closed after
  the one that answered Esc or a debug session ended before the save
  question.

  Nothing here reaches the screen, the windows or the assistant.  The box the
  question is shown in and the voice that says a start-up failure are hooks,
  as the window owner's are, so a unit test links this owner without the
  editor.

  Plain C: <stddef.h> only, so a unit test links it with the fit and format
  owners and nothing of the editor.
\*-------------------------------------------------------------------------*/

#include <stddef.h>

/* How many kinds the registry holds.  The kinds of the editor are twelve
   (section 12 of the design lists them); a full table is a start-up failure
   said on the terminal, not a kind silently left out. */
#define WPE_ENDWORK_KINDS_MAX 16

/* The room for one kind's sentence, in the form the screen shows. */
#define WPE_ENDWORK_LINE_MAX 256

/* What the answer of the question does with the work of one kind.  SAVED is
   work the answer can keep (a file with unsaved changes); KEPT is work the
   next start finds again (nothing is yet); ENDED is work that cannot be kept
   and is ended when the editor goes (a build, a command, a turn, the review
   of the assistant's changes); CHOICE is a question of its own, answered by a
   check box (the wastebasket). */
typedef enum {
 WPE_ENDWORK_SAVED,
 WPE_ENDWORK_KEPT,
 WPE_ENDWORK_ENDED,
 WPE_ENDWORK_CHOICE
} WpeEndworkFate;

/* One kind of pending work.  @id, @count and @say are required of every kind:
   @id names the kind in the trace, @count says how much work
   is pending (0: nothing, and the kind is not part of the question) and only
   reads, @say writes the sentence the user reads in the box (what will
   happen: it may show a command, and it is never stored).  @settle is
   required of a SAVED or a CHOICE kind and does what the answer said; @keep
   is for a KEPT or an ENDED kind and leaves on disk what the next start
   finds again (never for a SAVED one, whose @settle does that); @ended_by is
   required of an ENDED kind and names the function of the editor's teardown
   that ends it.  @mark is optional and only reads: a number that changes when
   the work itself changes at the same count (another file is unsaved, not the
   one the user saw), so the owner asks again about work and never about the
   words that show it, which a resize cuts differently.  @prepare is optional
   and is run once, before the question is thought of: it puts on disk what the
   next start finds again, so @count can say only what would be lost, and a
   user who loses nothing is asked nothing.  @leave is optional and is run once
   he has answered that the editor may go: it stops the work he agreed to end
   and puts on disk what it leaves behind.  The set is read again after it, so
   he is asked once more only about what turned out to be lost.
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
 unsigned long (*mark)(void);
 void (*prepare)(void);
 void (*leave)(void);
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
   to the user and writes back with the answer; @choice_at is the line of the
   CHOICE kind, which the box shows as that check box instead of as text, or
   -1 when no CHOICE kind is pending. */
typedef struct {
 WpeEndworkForm form;
 const char *title;
 const char **ids;
 const char **lines;
 const int *counts;      /* how much work each kind had when the question was built: asked once, kept with it */
 int count;
 int save_shown;
 WpeEndworkAnswer default_answer;
 int choice;
 int choice_at;
} WpeEndworkQuestion;

/* The box: shows @question and returns what the user chose.  NULL takes the
   hook back; with no box there is no way to ask, so nothing is ended, the
   editor stays and the voice says why. */
typedef WpeEndworkAnswer (*WpeEndworkBox)(WpeEndworkQuestion *question);
void wpe_endwork_box_set(WpeEndworkBox box);

/* The voice: says one line where the editor says its start-up failures (the
   terminal, before the screen is there).  NULL takes the hook back. */
typedef void (*WpeEndworkVoice)(const char *line);
void wpe_endwork_voice_set(WpeEndworkVoice voice);

/* The trace: one finished line of what the owner did, for the editor's own
   trace ($XWPE_UI_TRACE), so a row reads what happened without a screen:
   "endwork ask kinds=<ids>", "endwork answer=<save|drop|stay|go>",
   and "endwork settled".  NULL takes it back. */
typedef void (*WpeEndworkTrace)(const char *line);
void wpe_endwork_trace_set(WpeEndworkTrace trace);

/* The kind's own registration, called by the part of the editor that owns
   that work at its start.  Return: 0, or -1 when the table is full or the
   kind is incomplete (said on the terminal through the voice). */
int  wpe_endwork_register(const WpeEndworkKind *kind);

/* One kind's sentence made again, for the screen as it is now (a question that stays open while the terminal
   changes size).  Return: 0, or -1 when no kind of that name is registered. */
int  wpe_endwork_say_line(const char *id, int count, char *out, size_t n);

/* How many kinds have work pending: the number of items the question is
   about, 0 when there is nothing to ask. */
int  wpe_endwork_pending(void);

/* Ask the one question and settle the answer.  Return: WPE_ENDWORK_GO when
   the editor may end (every settle the answer calls for has run, then every
   keep; a quit with nothing pending runs the keeps too), or WPE_ENDWORK_STAY
   when it must not: the editor is exactly as it was, and nothing was written,
   whether the user cancelled, a save failed or there is no box.  When the
   set of pending work changed in any way while the box was open, the box is
   shown again and nothing is done. */
int  wpe_endwork_ask(void);

/* 1 while the one question is open: a close request then does nothing. */
int wpe_endwork_asking(void);

/* Run every kind's keep without asking: the end nobody was asked about,
   where there is no answer to settle with. */
void wpe_endwork_keep_all(void);

/* For the unit test only: forget every kind and the hooks, so a row finds the
   owner as a start of the editor does. */
void wpe_endwork_test_forget(void);

#endif /* __WE_ENDWORK_H */
