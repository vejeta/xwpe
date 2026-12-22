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

/** The pending kinds at one moment: which they are, how much each has, and
    each one's sentence in the form the screen shows.  Static, so a question
    costs neither stack nor an allocation at the end of a session. */
typedef struct {
 int n;
 int at[WPE_ENDWORK_KINDS_MAX];
 int counts[WPE_ENDWORK_KINDS_MAX];
 char lines[WPE_ENDWORK_KINDS_MAX][ENDWORK_SHOWN_MAX];
} EndworkSet;

static EndworkSet endwork_asked_set;
static EndworkSet endwork_now_set;
static const char *endwork_line_at[WPE_ENDWORK_KINDS_MAX];
static const char *endwork_id_at[WPE_ENDWORK_KINDS_MAX];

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
  endwork_kind_line(&endwork_kinds[set->at[i]], set->counts[i],
                    set->lines[i], sizeof set->lines[i]);
}

/**
 * endwork_set_same - Is what is pending the same as what was asked about?
 * @a/@b: two readings.
 * Return: 1 when the same kinds have the same counts and the same sentences.
 *
 * The loop runs under the box, so a build can end, a reply arrive or the
 * assistant start a command while the user reads.  A set that changed in any
 * way (a kind came, went, grew, shrank, or names another file) is asked about
 * again with its new lines and nothing is done: the user answers what they
 * saw, never what they did not.
 */
static int endwork_set_same(const EndworkSet *a, const EndworkSet *b)
{
 int i;

 if (a->n != b->n)
  return(0);
 for (i = 0; i < a->n; i++)
 {
  if (a->at[i] != b->at[i] || a->counts[i] != b->counts[i])
   return(0);
  if (strcmp(a->lines[i], b->lines[i]) != 0)
   return(0);
 }
 return(1);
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

 for (i = 0; i < set->n; i++)
 {
  const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

  endwork_line_at[i] = set->lines[i];
  endwork_id_at[i] = kind->id;
  if (kind->fate == WPE_ENDWORK_SAVED)
   saved = 1;
  else if (kind->fate == WPE_ENDWORK_ENDED)
   ended = 1;
 }
 q->form = endwork_form_of(set);
 q->title = ENDWORK_TITLE;
 q->ids = endwork_id_at;
 q->lines = endwork_line_at;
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
 * endwork_settle - Do what the answer said, kind by kind.
 * @set: the pending kinds as the user saw them (read again at GO, so a kind
 * that went to zero is not in it); @answer: the box's; @choice: the check
 * box's state.
 * Return: 0, or 1 when a kind refused (it has said why itself) and the quit
 * is off.
 *
 * In registration order: every SAVED kind with the answer, then every CHOICE
 * kind with the check box's state.
 */
static int endwork_settle(const EndworkSet *set, WpeEndworkAnswer answer,
                          int choice)
{
 static const WpeEndworkFate order[] = { WPE_ENDWORK_SAVED, WPE_ENDWORK_CHOICE };
 int k, i;

 for (k = 0; k < 2; k++)
 {
  for (i = 0; i < set->n; i++)
  {
   const WpeEndworkKind *kind = &endwork_kinds[set->at[i]];

   if (kind->fate != order[k] || !kind->settle)
    continue;
   if (kind->settle(endwork_settle_arg(order[k], answer, choice)) != 0)
    return(1);
  }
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
 * GO means every settle the answer calls for has run, then every keep.  If
 * what is pending changed in any way while the box was open, the box is shown
 * again and nothing is done.
 */
int wpe_endwork_ask(void)
{
 WpeEndworkQuestion question;
 WpeEndworkAnswer answer;
 int choice = 0;

 for (;;)
 {
  endwork_set_read(&endwork_asked_set);
  if (endwork_asked_set.n == 0)
   return(endwork_end_now());   /* nothing to ask: the editor ends */
  endwork_question_build(&endwork_asked_set, choice, &question);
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
  choice = question.choice;
  endwork_trace_word("endwork answer=", endwork_answer_word(answer));
  if (answer == WPE_ENDWORK_ANSWER_STAY)
   return(WPE_ENDWORK_STAY);
  endwork_set_read(&endwork_now_set);
  if (!endwork_set_same(&endwork_asked_set, &endwork_now_set))
   continue;                  /* the set changed under the box: ask again */
  if (endwork_settle(&endwork_now_set, answer, choice) != 0)
   return(WPE_ENDWORK_STAY);
  endwork_trace_word("endwork settled", "");
  return(endwork_end_now());
 }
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
}
