/* we_endwork.c -- the work that is pending when the editor ends
   Copyright (C) 2026 Juan Manuel Mendez Rey
   This file is part of xwpe and is distributed under the GNU General Public
   License, version 2 or later.

   One owner for the work the editor has in flight and the one question that
   asks what to do with it.  Each part of the editor that can be busy
   registers its kind where it sets itself up; nothing here keeps a list of
   the editor's kinds and nothing here reaches the screen, the windows or the
   assistant.

   What the user gains: a quit asks once, says what it will do with
   everything that is going on, and does nothing of it until the answer is
   given.

   How: the registry is a table of at most WPE_ENDWORK_KINDS_MAX kinds, in
   the order they registered, which is the order of the lines of the
   question.  The question is built here and shown by a hook (the box), as
   the window owner's hooks are, so this file links without the editor. */

#include <string.h>

#include "we_endwork.h"
#include "we_fit.h"
#include "we_fmt.h"

/* The room for the shown form of one kind's sentence. */
#define ENDWORK_SHOWN_MAX WPE_FIT_SIZE(WPE_ENDWORK_LINE_MAX)

/* The title of the one question. */
#define ENDWORK_TITLE "Quit xwpe?"

/* The registry: the kinds in the order they registered. */
static WpeEndworkKind endwork_kinds[WPE_ENDWORK_KINDS_MAX];
static int endwork_registered;

/* The hooks: the box that shows the question, the voice that says a
   start-up failure where the editor says them, and the trace a row reads. */
static WpeEndworkBox endwork_box;
static WpeEndworkVoice endwork_voice;
static WpeEndworkTrace endwork_trace;

/* 1 while a question is open: a second ask under it answers STAY. */
static int endwork_asking;

/** The pending kinds at one moment: which they are, how much each has, and
    each one's sentence in the form the screen shows.  Static, so a question
    costs neither stack nor an allocation at the end of a session. */
typedef struct {
 int n;
 int at[WPE_ENDWORK_KINDS_MAX];
 int counts[WPE_ENDWORK_KINDS_MAX];
 unsigned long marks[WPE_ENDWORK_KINDS_MAX];
 char lines[WPE_ENDWORK_KINDS_MAX][ENDWORK_SHOWN_MAX];
} EndworkSet;

static EndworkSet endwork_asked_set;
static EndworkSet endwork_now_set;
static const char *endwork_line_at[WPE_ENDWORK_KINDS_MAX];
static const char *endwork_id_at[WPE_ENDWORK_KINDS_MAX];
static int endwork_count_at[WPE_ENDWORK_KINDS_MAX];

/**
 * endwork_say - Say one line where the editor says its start-up failures.
 * @line: the line; nothing is said with no voice.
 */
static void endwork_say(const char *line)
{
 if (endwork_voice)
  endwork_voice(line);
}

/**
 * endwork_trace_word - Trace a line made of a fixed start and one word.
 * @start: the fixed start; @word: what follows it.
 */
static void endwork_trace_word(const char *start, const char *word)
{
 char line[WPE_ENDWORK_LINE_MAX];

 if (!endwork_trace)
  return;
 WPE_FMT_SHOWN(line, "%s%s", start, word);
 endwork_trace(line);
}

/**
 * endwork_shown - One line in the form the screen shows, whole.
 * @text: the line; @out/@n: the storage, ENDWORK_SHOWN_MAX bytes hold any
 * sentence of WPE_ENDWORK_LINE_MAX cells.
 *
 * A name from outside the editor (a file, a command the assistant chose, a
 * program) never reaches the box as it is: a control byte is ^X, a byte that
 * is no character is \xnn, a character that reorders or hides text is
 * \uNNNN.  So a name cannot push out the lines that tell what is lost or
 * drive the terminal it is drawn on.
 */
static void endwork_shown(char *out, size_t n, const char *text)
{
 (void)wpe_fit_start(out, n, text, WPE_ENDWORK_LINE_MAX);
}

/**
 * endwork_kind_line - One kind's sentence, in the form the screen shows.
 * @kind: the kind; @count: how much work it has; @out/@n: the storage.
 */
static void endwork_kind_line(const WpeEndworkKind *kind, int count,
                              char *out, size_t n)
{
 char line[WPE_ENDWORK_LINE_MAX];

 line[0] = '\0';
 kind->say(line, sizeof line, count);
 endwork_shown(out, n, line);
}

/* ---- the registry ---- */

/**
 * wpe_endwork_say_line - One kind's sentence again, for the screen as it is now.
 * @id: the kind's name (as the question holds it); @count: how much work it had when the question was built
 * (the question's own counts); @out/@n: the storage.
 * Return: 0, or -1 when no kind of that name is registered.
 *
 * What the user gets: a question that stays open while the terminal changes size says its lines for
 * the new width (the names of the unsaved files that now fit), instead of the copy that was cut for
 * the size it opened at.  The facts are not asked again: a kind's count can start a program (the
 * assistant's review asks git), and the window's edge would stand still while it ran.
 */
int wpe_endwork_say_line(const char *id, int count, char *out, size_t n)
{
 int i;

 for (i = 0; i < endwork_registered; i++)
  if (strcmp(endwork_kinds[i].id, id) == 0)
  {
   endwork_kind_line(&endwork_kinds[i], count, out, n);
   return(0);
  }
 return(-1);
}

/**
 * endwork_kind_complete - Does this kind hold everything its fate needs?
 * @kind: the kind to register.
 * Return: 1 when it may be registered, else 0.
 *
 * The static check (tests/check-session-end.sh, clause C10) refuses an
 * initializer that lacks one of these; this refuses the same kind reaching
 * the table another way, so a missing function is a said refusal and not a
 * jump through NULL at the end of a session.
 */
static int endwork_kind_complete(const WpeEndworkKind *kind)
{
 if (!kind || !kind->id || !kind->id[0] || !kind->count || !kind->say)
  return(0);
 if (kind->fate == WPE_ENDWORK_ENDED && (!kind->ended_by || !kind->ended_by[0]))
  return(0);
 if ((kind->fate == WPE_ENDWORK_SAVED || kind->fate == WPE_ENDWORK_CHOICE)
     && !kind->settle)
  return(0);
 if (kind->fate == WPE_ENDWORK_SAVED && kind->keep)
  return(0);                  /* its settle is its only write (11.1) */
 return(1);
}

/**
 * wpe_endwork_register - Add one kind of pending work.
 * @kind: the kind, copied; registered once, where its own owner sets up.
 * Return: 0, or -1 when the kind is incomplete or the table is full.
 *
 * What the user gains: every part of the editor that can be busy is named in
 * the one question, and a kind that could not be registered is said on the
 * terminal at the start instead of being silently missing at the end.
 */
int wpe_endwork_register(const WpeEndworkKind *kind)
{
 char line[WPE_ENDWORK_LINE_MAX];

 if (!endwork_kind_complete(kind))
 {
  WPE_FMT_SHOWN(line, "a kind of pending work was not registered: "
                "it lacks a name, a count, a sentence, or what its fate needs");
  endwork_say(line);
  return(-1);
 }
 if (endwork_registered >= WPE_ENDWORK_KINDS_MAX)
 {
  WPE_FMT_SHOWN(line, "a kind of pending work was not registered: "
                "the table holds %d", WPE_ENDWORK_KINDS_MAX);
  endwork_say(line);
  return(-1);
 }
 endwork_kinds[endwork_registered++] = *kind;
 return(0);
}

/**
 * endwork_pending_at - The kinds that have work now, in registration order.
 * @at: receives their indices; @counts: receives how much work each has;
 * @room: how many both hold.
 * Return: how many kinds are pending.
 *
 * A count only reads: it may be called from the loop at any time, so it
 * takes no lock, asks no question, starts nothing and reaps nothing.
 */
static int endwork_pending_at(int *at, int *counts, int room)
{
 int i, n = 0;

 for (i = 0; i < endwork_registered && n < room; i++)
 {
  counts[n] = endwork_kinds[i].count();
  if (counts[n] <= 0)
   continue;
  at[n] = i;
  n++;
 }
 return(n);
}

/**
 * wpe_endwork_pending - How many kinds have work pending.
 * Return: the number of items a question would be about; 0: nothing to ask.
 */
int wpe_endwork_pending(void)
{
 int at[WPE_ENDWORK_KINDS_MAX], counts[WPE_ENDWORK_KINDS_MAX];

 return(endwork_pending_at(at, counts, WPE_ENDWORK_KINDS_MAX));
}

/* ---- the one question ---- */

/**
 * endwork_set_read - Read what is pending now, with each kind's sentence.
 * @set: receives the kinds, their counts and their sentences.
 */
static void endwork_set_read(EndworkSet *set)
{
 int i;

 set->n = endwork_pending_at(set->at, set->counts, WPE_ENDWORK_KINDS_MAX);
 for (i = 0; i < set->n; i++)
 {
  const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

  endwork_kind_line(kind, set->counts[i], set->lines[i], sizeof set->lines[i]);
  set->marks[i] = 0;
  if (kind->mark)
   set->marks[i] = kind->mark();
 }
}

/**
 * endwork_set_find - Where a kind is in a reading.
 * @set: the reading; @at: the kind's index in the registry.
 * Return: its place in @set, or -1 when the kind has no work in it.
 */
static int endwork_set_find(const EndworkSet *set, int at)
{
 int i;

 for (i = 0; i < set->n; i++)
  if (set->at[i] == at)
   return(i);
 return(-1);
}

/**
 * endwork_work_new - Is there work now that the user was not asked about?
 * @asked: what the box showed; @now: what is pending now.
 * Return: 1 when a kind pending now was not in the box, or has another count
 * or another mark (the work itself changed: a file other than the one the
 * user saw); else 0.  The sentences are never compared: a resize cuts them
 * differently and nothing changed.
 *
 * The loop runs under the box, so a build can end, a reply arrive or the
 * assistant start a command while the user reads.  New or changed work is
 * asked about again with its new lines and nothing is done: the user answers
 * what they saw, never what they did not.  Work that only ended under the
 * box is not asked about again; it is simply left out of what is settled.
 */
static int endwork_work_new(const EndworkSet *asked, const EndworkSet *now)
{
 int i, k;

 for (i = 0; i < now->n; i++)
 {
  k = endwork_set_find(asked, now->at[i]);
  if (k < 0)
   return(1);
  if (asked->counts[k] != now->counts[i])
   return(1);
  if (asked->marks[k] != now->marks[i])
   return(1);
 }
 return(0);
}

/**
 * endwork_saved_left - Is a SAVED kind still pending?
 * @set: a reading taken after the saves of a "save" answer.
 * Return: 1 when one is: its work appeared while the file was being saved.
 */
static int endwork_saved_left(const EndworkSet *set)
{
 int i;

 for (i = 0; i < set->n; i++)
  if (endwork_kinds[set->at[i]].fate == WPE_ENDWORK_SAVED)
   return(1);
 return(0);
}

/**
 * endwork_default_answer - The button Enter takes for this set.
 * @saved: a SAVED kind is pending; @ended: an ENDED kind is pending.
 * Return: the answer, never one that loses work.
 *
 * Enter takes the button that loses nothing: saving loses nothing, so with
 * only work that can be saved Enter saves; stopping a turn, a build or a
 * debug session loses it, so there Enter is Cancel and quitting takes the
 * letter.  A CHOICE never moves it: its box is off by default and off loses
 * nothing.
 */
static WpeEndworkAnswer endwork_default_answer(int saved, int ended)
{
 if (ended)
  return(WPE_ENDWORK_ANSWER_STAY);
 if (saved)
  return(WPE_ENDWORK_ANSWER_SAVE);
 return(WPE_ENDWORK_ANSWER_DROP);
}

/**
 * endwork_form_of - Which box a set is asked in.
 * @set: the pending kinds.
 * Return: the box a single unsaved file has always had when that is all
 * there is, else the list.
 */
static WpeEndworkForm endwork_form_of(const EndworkSet *set)
{
 if (set->n == 1 && set->counts[0] == 1
     && strcmp(endwork_kinds[set->at[0]].id, WPE_ENDWORK_UNSAVED_ID) == 0)
  return(WPE_ENDWORK_ONE_FILE);
 return(WPE_ENDWORK_LIST);
}

/**
 * endwork_question_build - Make the question a set is asked in.
 * @set: the pending kinds; @choice: the check box's state; @q: receives it.
 */
static void endwork_question_build(const EndworkSet *set, int choice,
                                   WpeEndworkQuestion *q)
{
 int i, saved = 0, ended = 0;

 q->choice_at = -1;
 for (i = 0; i < set->n; i++)
 {
  const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

  endwork_line_at[i] = set->lines[i];
  endwork_id_at[i] = kind->id;
  endwork_count_at[i] = set->counts[i];
  if (kind->fate == WPE_ENDWORK_SAVED)
   saved = 1;
  else if (kind->fate == WPE_ENDWORK_ENDED)
   ended = 1;
  else if (kind->fate == WPE_ENDWORK_CHOICE && q->choice_at < 0)
   q->choice_at = i;
 }
 q->form = endwork_form_of(set);
 q->title = ENDWORK_TITLE;
 q->ids = endwork_id_at;
 q->lines = endwork_line_at;
 q->counts = endwork_count_at;
 q->count = set->n;
 q->save_shown = saved;
 q->default_answer = endwork_default_answer(saved, ended);
 q->choice = choice;
}

/**
 * endwork_trace_ask - Say in the trace which kinds the question is about.
 * @n: how many; the ids are the ones of the question.
 */
static void endwork_trace_ask(int n)
{
 char line[WPE_ENDWORK_LINE_MAX];
 WpeFmtText text;
 int i;

 if (!endwork_trace)
  return;
 wpe_fmt_begin_shown(&text, line, sizeof line);
 wpe_fmt_add(&text, "endwork ask kinds=");
 for (i = 0; i < n; i++)
 {
  if (i)
   wpe_fmt_add(&text, ",");
  wpe_fmt_add(&text, "%s", endwork_id_at[i]);
 }
 if (wpe_fmt_end(&text, NULL) == WPE_FMT_FAILED)
  return;                     /* nothing to say that is whole */
 endwork_trace(line);
}

/**
 * endwork_answer_word - The word the trace says of a box's answer.
 * @answer: the box's.
 * Return: "stay", "save" or "drop".
 */
static const char *endwork_answer_word(WpeEndworkAnswer answer)
{
 if (answer == WPE_ENDWORK_ANSWER_STAY)
  return("stay");
 if (answer == WPE_ENDWORK_ANSWER_SAVE)
  return("save");
 return("drop");
}

/**
 * endwork_settle_arg - What a kind's settle is told.
 * @fate: SAVED or CHOICE; @answer: the box's; @choice: the check box's state.
 * Return: for a SAVED kind 1 to write and 0 to drop; for a CHOICE kind the
 * check box's state.
 */
static int endwork_settle_arg(WpeEndworkFate fate, WpeEndworkAnswer answer,
                              int choice)
{
 if (fate == WPE_ENDWORK_CHOICE)
  return(choice);
 return(answer == WPE_ENDWORK_ANSWER_SAVE);
}

/**
 * endwork_settle - Do what the answer said for the kinds of one fate.
 * @set: the pending kinds, read at GO (so a kind that went to zero is not in
 * it); @fate: SAVED or CHOICE; @answer: the box's; @choice: the check box's
 * state.
 * Return: 0, or 1 when a kind refused (it has said why itself) and the quit
 * is off.
 *
 * In registration order.  The SAVED kinds are settled first and the CHOICE
 * kinds only after the set was read again, because a removal cannot be
 * undone.
 */
static int endwork_settle(const EndworkSet *set, WpeEndworkFate fate,
                          WpeEndworkAnswer answer, int choice)
{
 int i;

 for (i = 0; i < set->n; i++)
 {
  const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

  if (kind->fate != fate || !kind->settle)
   continue;
  if (kind->settle(endwork_settle_arg(fate, answer, choice)) != 0)
   return(1);
 }
 return(0);
}

/**
 * endwork_end_now - The editor may end: keep what survives and say so.
 * Return: WPE_ENDWORK_GO.
 */
static int endwork_end_now(void)
{
 wpe_endwork_keep_all();
 endwork_trace_word("endwork answer=", "go");
 return(WPE_ENDWORK_GO);
}

/** endwork_leave_all - He said that the editor may go: let each kind stop its work and save what it leaves. */
static void endwork_leave_all(void)
{
 int i;

 for (i = 0; i < endwork_registered; i++)
  if (endwork_kinds[i].leave)
   endwork_kinds[i].leave();
}

/* What one round of the question answers besides GO and STAY: work that the
   user was not asked about appeared, so the box is shown again. */
#define ENDWORK_AGAIN 2

/**
 * endwork_answered - Do what a "save" or "drop" answer says.
 * @answer: the box's; @choice: the check box's state.
 * Return: GO, STAY (a kind refused), or ENDWORK_AGAIN.
 *
 * The set is read again at GO and, after the saves, once more: a save can
 * ask a question of its own and the loop runs under it, so work can appear
 * while a file is written.  New or changed work, or a SAVED kind that is
 * still pending after a "save", asks again before anything cannot be undone;
 * only then are the CHOICE kinds settled.  Between the two each kind may stop
 * what he agreed to end and save what it leaves (@leave): something that could
 * not be saved is work he was not asked about.
 */
static int endwork_answered(WpeEndworkAnswer answer, int choice)
{
 endwork_set_read(&endwork_now_set);
 if (endwork_work_new(&endwork_asked_set, &endwork_now_set))
  return(ENDWORK_AGAIN);
 if (endwork_settle(&endwork_now_set, WPE_ENDWORK_SAVED, answer, choice) != 0)
  return(WPE_ENDWORK_STAY);
 endwork_set_read(&endwork_now_set);
 if (endwork_work_new(&endwork_asked_set, &endwork_now_set))
  return(ENDWORK_AGAIN);
 if (answer == WPE_ENDWORK_ANSWER_SAVE && endwork_saved_left(&endwork_now_set))
  return(ENDWORK_AGAIN);
 endwork_leave_all();
 endwork_set_read(&endwork_now_set);
 if (endwork_work_new(&endwork_asked_set, &endwork_now_set))
  return(ENDWORK_AGAIN);
 if (endwork_settle(&endwork_now_set, WPE_ENDWORK_CHOICE, answer, choice) != 0)
  return(WPE_ENDWORK_STAY);
 endwork_trace_word("endwork settled", "");
 return(endwork_end_now());
}

/**
 * endwork_round - Show the question once and act on the answer.
 * @choice: the check box's state, carried from the box before; updated.
 * Return: GO, STAY or ENDWORK_AGAIN.
 */
static int endwork_round(int *choice)
{
 WpeEndworkQuestion question;
 WpeEndworkAnswer answer;

 endwork_set_read(&endwork_asked_set);
 if (endwork_asked_set.n == 0)
  return(endwork_end_now());    /* nothing to ask: the editor ends */
 endwork_question_build(&endwork_asked_set, *choice, &question);
 endwork_trace_ask(endwork_asked_set.n);
 if (!endwork_box)
 {
  /* No way to ask: nothing is ended and the editor stays. */
  endwork_say("the editor cannot ask what to do with the work that is "
              "pending: nothing was ended");
  endwork_trace_word("endwork answer=", "stay");
  return(WPE_ENDWORK_STAY);
 }
 answer = endwork_box(&question);
 *choice = question.choice;
 endwork_trace_word("endwork answer=", endwork_answer_word(answer));
 if (answer == WPE_ENDWORK_ANSWER_STAY)
  return(WPE_ENDWORK_STAY);
 return(endwork_answered(answer, *choice));
}

/** endwork_prepare_all - Let each kind put on disk what survives the editor, before anything is asked. */
static void endwork_prepare_all(void)
{
 int i;

 for (i = 0; i < endwork_registered; i++)
  if (endwork_kinds[i].prepare)
   endwork_kinds[i].prepare();
}

/**
 * wpe_endwork_ask - Ask the one question and settle the answer.
 * Return: WPE_ENDWORK_GO when the editor may end, WPE_ENDWORK_STAY when it
 * must not.
 *
 * What the user gains: one question that says what the end will do with
 * everything that is going on, and nothing ended, stopped, closed or written
 * before the answer.  With nothing pending there is no box at all and the
 * editor ends as it does today.  STAY leaves the editor exactly as it was:
 * a cancelled question, a save that failed and a missing box write nothing.
 * GO means every settle the answer calls for has run, then every keep.  New
 * or changed work that appeared while the box was open is asked about again;
 * work that only ended is not.  A second ask while one is open answers STAY
 * and touches nothing: the box on the screen is the one the user answers.
 */
int wpe_endwork_ask(void)
{
 int choice = 0, result;

 if (endwork_asking)
  return(WPE_ENDWORK_STAY);
 endwork_asking = 1;
 endwork_prepare_all();
 do
  result = endwork_round(&choice);
 while (result == ENDWORK_AGAIN);
 endwork_asking = 0;
 return(result);
}

/**
 * wpe_endwork_asking - Is the one question on the screen now?
 * Return: 1 while wpe_endwork_ask has its box open, else 0.
 *
 * A close request of the window manager or the compositor that arrives while
 * the question is open is the same request again: it asks nothing more and
 * leaves the question as it is.
 */
int wpe_endwork_asking(void)
{
 return(endwork_asking);
}

/**
 * wpe_endwork_keep_all - Put on disk what survives the editor.
 *
 * Every kind's keep, in registration order, with no question and no wait:
 * the conversation, the options when autosave is on.  Run by an answer that
 * ends the editor and by a quit with nothing pending, and never by an answer
 * that keeps the editor.  A keep that has nothing new writes nothing, so
 * calling it twice is harmless.
 */
void wpe_endwork_keep_all(void)
{
 int i;

 for (i = 0; i < endwork_registered; i++)
  if (endwork_kinds[i].keep)
   endwork_kinds[i].keep();
}

/* ---- the hooks ---- */

/**
 * wpe_endwork_box_set - Tell the owner what shows the one question.
 * @box: shows the question and returns the answer; NULL takes it back.
 */
void wpe_endwork_box_set(WpeEndworkBox box)
{
 endwork_box = box;
}

/**
 * wpe_endwork_voice_set - Tell the owner where a start-up failure is said.
 * @voice: says one line; NULL takes it back.
 */
void wpe_endwork_voice_set(WpeEndworkVoice voice)
{
 endwork_voice = voice;
}

/**
 * wpe_endwork_trace_set - Tell the owner where its lines are traced.
 * @trace: takes one finished line; NULL takes it back.
 */
void wpe_endwork_trace_set(WpeEndworkTrace trace)
{
 endwork_trace = trace;
}

/**
 * wpe_endwork_test_forget - Forget everything the owner holds.
 *
 * For the unit test only: a row must find the registry and the hooks as a
 * start of the editor finds them.
 */
void wpe_endwork_test_forget(void)
{
 memset(endwork_kinds, 0, sizeof endwork_kinds);
 endwork_registered = 0;
 endwork_box = NULL;
 endwork_voice = NULL;
 endwork_trace = NULL;
 endwork_asking = 0;
}
